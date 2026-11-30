#pragma once

// CoreProject independently written engine header: std_shadows.glsl
//
// Projective shadow casting and receiving.  The math follows the contract the
// shaders use: a projected texture coordinate, a depth comparison, and the
// blend-mode-dependent caster alpha.
#include <std.glsl>

#ifdef sc_ProjectiveShadowsCaster
uniform float sc_ShadowDensity;
#if (sc_ExporterVersion >= 77)
uniform vec4 sc_ShadowColor;
#endif

#ifdef FRAGMENT_SHADER
float getShadowAlpha(vec4 color, float alphaTestThreshold)
{
#if defined(sc_BlendMode_Normal) || defined(sc_BlendMode_AlphaToCoverage) || defined(sc_BlendMode_PremultipliedAlphaHardware)
    return color.a;
#elif defined(sc_BlendMode_PremultipliedAlpha)
    return clamp(color.a * 2.0, 0.0, 1.0);
#elif defined(sc_BlendMode_AddWithAlphaFactor)
    return clamp(dot(color.rgb, vec3(color.a)), 0.0, 1.0);
#elif defined(sc_BlendMode_AlphaTest)
    return color.a < alphaTestThreshold ? 0.0 : 1.0;
#elif defined(sc_BlendMode_Multiply)
    return (1.0 - dot(color.rgb, vec3(0.33333))) * color.a;
#elif defined(sc_BlendMode_MultiplyOriginal)
    return (1.0 - clamp(dot(color.rgb, vec3(1.0)), 0.0, 1.0)) * color.a;
#elif defined(sc_BlendMode_ColoredGlass)
    return clamp(dot(color.rgb, vec3(1.0)), 0.0, 1.0) * color.a;
#elif defined(sc_BlendMode_Add)
    return clamp(dot(color.rgb, vec3(1.0)), 0.0, 1.0);
#elif defined(sc_BlendMode_Screen)
    return dot(color.rgb, vec3(0.33333)) * color.a;
#elif defined(sc_BlendMode_Min)
    return 1.0 - clamp(dot(color.rgb, vec3(1.0)), 0.0, 1.0);
#elif defined(sc_BlendMode_Max)
    return clamp(dot(color.rgb, vec3(1.0)), 0.0, 1.0);
#else
    return color.a;
#endif
}

float getShadowAlpha(vec4 color)
{
    return getShadowAlpha(color, 0.0);
}

vec4 getShadowColor(float alpha)
{
    float term = sc_ShadowDensity * alpha;
#if (sc_ExporterVersion < 68)
    term = 1.0 - term;
#endif
    return vec4(term);
}

#if (sc_ExporterVersion >= 77)
vec4 evaluateShadowCasterColor(vec3 shadowCasterColor, float alpha)
{
    float term = sc_ShadowDensity * alpha;
    vec3 colour = mix(sc_ShadowColor.rgb, sc_ShadowColor.rgb * shadowCasterColor, sc_ShadowColor.a);
    return vec4(colour, term);
}
vec4 evaluateShadowCasterColor(vec4 shadowCasterColor)
{
    return evaluateShadowCasterColor(shadowCasterColor.rgb, getShadowAlpha(shadowCasterColor));
}
#endif
#endif // FRAGMENT_SHADER
#endif // sc_ProjectiveShadowsCaster

#ifdef sc_ProjectiveShadowsReceiver
varying vec2 varShadowTex;
uniform sampler2D sc_ShadowTexture;
uniform mat4 sc_ProjectorMatrix;

#if (sc_ExporterVersion >= 68)
uniform float sc_ShadowDensity;
#if (sc_ExporterVersion >= 77)
uniform vec4 sc_ShadowColor;
#endif
#endif

#ifdef VERTEX_SHADER
vec2 getProjectedTexCoords(vec4 vertexPosition)
{
#if (sc_RenderingSpace == SC_RENDERING_SPACE_WORLD)
    vec4 world = vertexPosition;
#elif (sc_RenderingSpace == SC_RENDERING_SPACE_OBJECT)
    vec4 world = sc_ModelMatrix * vertexPosition;
#else
    #error Unsupported rendering space for shadows
#endif
    vec4 projected = sc_ProjectorMatrix * world;
    return projected.xy / projected.w * 0.5 + 0.5;
}
#endif

#ifdef FRAGMENT_SHADER
float getShadowTexClipFactor()
{
    vec2 centred = abs(varShadowTex - 0.5);
    return step(max(centred.x, centred.y), 0.5);
}

float getShadowSample()
{
    vec2 sampleValue = texture(sc_ShadowTexture, varShadowTex).ra;
    float result = sampleValue.x;
#if (sc_ExporterVersion >= 77)
    result = sampleValue.y;
#endif
#if (sc_ExporterVersion >= 68)
    result = 1.0 - result * sc_ShadowDensity * getShadowTexClipFactor();
#else
    result = clamp(result + 1.0 - getShadowTexClipFactor(), 0.0, 1.0);
#endif
    return result;
}

#if (sc_ExporterVersion >= 77)
vec3 evaluateShadow(vec3 inputColor)
{
    vec4 sampleValue = texture(sc_ShadowTexture, varShadowTex) * getShadowTexClipFactor();
    vec3 shadowColor = mix(sc_ShadowColor.rgb, sc_ShadowColor.rgb * sampleValue.rgb, sc_ShadowColor.a);
    float density = sampleValue.a * sc_ShadowDensity;
    return mix(inputColor, inputColor * shadowColor, density);
}
vec3 evaluateShadow()
{
    return evaluateShadow(vec3(1.0));
}
#endif
#endif // FRAGMENT_SHADER
#endif // sc_ProjectiveShadowsReceiver
