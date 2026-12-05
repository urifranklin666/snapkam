// CoreProject independently written engine header: required.glsl
//
// The environment every archived Lens shader expects: precision qualifiers,
// ES 3.00 compatibility aliases, stereo constants, fragment outputs and the
// few global helpers.  Behaviour is taken from the public contract the
// shaders use, not from Snap's implementation.
#pragma once

#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
precision highp int;

// The ES profiles the client's header names. Shaders compare SC_GLES_VERSION
// (which neither header defines) against one of these, so leaving them out made
// every `#if SC_GLES_VERSION == SC_GLES_VERSION_20` true: the ES2 branch, e.g.
// the warp channel signed_blendsss.glsl reads (.ra instead of .rg).
#ifdef GL_ES
#define SC_GLES_VERSION_20 2000
#define SC_GLES_VERSION_30 3000
#define SC_GLES_VERSION_31 3100
#define SC_GLES_VERSION_32 3200
#endif

#ifndef SC_EPSILON
#define SC_EPSILON 1e-6
#endif

// The client's engine gives Lens shaders a mod() with a small epsilon inside
// the floor, working around a driver that could read floor(x / x) as 0.  Lens
// wrap, dither and atlas maths is written against those values, so the same
// expression is used here.
#define mod(x, y) (x - y * floor((x + 1e-6) / y))

#ifndef sc_ExporterVersion
#define sc_ExporterVersion 130
#endif

#ifndef sc_FragmentPrecision
#define sc_FragmentPrecision highp
#endif

#ifndef sc_VertexPrecision
#define sc_VertexPrecision highp
#endif

// Rendering spaces (the host passes sc_RenderingSpace as a number).
#define SC_RENDERING_SPACE_OBJECT 1
#define SC_RENDERING_SPACE_WORLD 2
#define SC_RENDERING_SPACE_SCREEN 3
#define SC_RENDERING_SPACE_SCREEN_MV 4

// Depth algorithms.
#define SC_DEPTH_BUFFER_MODE_REGULAR 0
#define SC_DEPTH_BUFFER_MODE_LOGARITHMIC 1

// Stereo modes.
#define sc_StereoRendering_Disabled 0
#define sc_StereoRendering_InstancedClipped 1
#define sc_StereoRendering_Multiview 2
#ifndef sc_StereoRenderingMode
#define sc_StereoRenderingMode sc_StereoRendering_Disabled
#endif
#ifndef sc_NumStereoViews
#define sc_NumStereoViews 1
#endif
#ifndef sc_StereoViewIndex
#define sc_StereoViewIndex 0
#endif

// ES 2.0 -> ES 3.00 syntax, the aliases the archived shaders expect.
#ifdef sc_EnableFeatureLevelES3
    #ifdef VERTEX_SHADER
        #define attribute in
        #define varying out
    #endif
    #ifdef FRAGMENT_SHADER
        #define varying in
    #endif
    #define gl_FragColor sc_FragData0
    #define texture2D texture
    #define texture2DLod textureLod
    #define texture2DLodEXT textureLod
    #define sc_CanUseTextureLod 1
#endif

#ifndef sc_CanUseTextureLod
#define sc_CanUseTextureLod 0
#endif

// Sampler type used for camera/external textures.
#ifndef sc_SamplerExternalOES
#define sc_SamplerExternalOES sampler2D
#endif

#ifdef SC_ENABLE_INSTANCED_RENDERING
#ifndef sc_EnableInstancing
#define sc_EnableInstancing 1
#endif
#endif

#ifdef VERTEX_SHADER
#ifdef sc_EnableInstancing
    #ifdef sc_EnableInstancingFallback
    #define sc_GlobalInstanceID (sc_FallbackInstanceID)
    #else
    #define sc_GlobalInstanceID gl_InstanceID
    #endif
    #ifndef sc_LocalInstanceID
    #define sc_LocalInstanceID sc_GlobalInstanceID
    #endif
#else
    #ifndef sc_GlobalInstanceID
    #define sc_GlobalInstanceID 0
    #endif
    #ifndef sc_LocalInstanceID
    #define sc_LocalInstanceID 0
    #endif
#endif
#define sc_GetLocalInstanceID() sc_LocalInstanceID
#endif

// UV flip hook; desktop and mobile agree, so it is the identity here.
vec2 sc_platformUVFlip(vec2 uv) { return uv; }

// The clip-space writer.  std_vs.glsl replaces this with its stereo-aware
// version when it is included.
#ifndef scOutPos
#define scOutPos(clipPosition) gl_Position = clipPosition
#endif

#ifdef FRAGMENT_SHADER

#ifndef sc_FragDataCount
#ifdef sc_MultipleRenderTarget
#define sc_FragDataCount sc_MultipleRenderTarget
#else
#define sc_FragDataCount 1
#endif
#endif

#if sc_FragDataCount >= 1
layout(location = 0) out sc_FragmentPrecision vec4 sc_FragData0;
#endif
#if sc_FragDataCount >= 2
layout(location = 1) out sc_FragmentPrecision vec4 sc_FragData1;
#endif
#if sc_FragDataCount >= 3
layout(location = 2) out sc_FragmentPrecision vec4 sc_FragData2;
#endif
#if sc_FragDataCount >= 4
layout(location = 3) out sc_FragmentPrecision vec4 sc_FragData3;
#endif

#if sc_FragDataCount < 2
vec4 sc_FragData1 = vec4(0.0);
#define sc_writeFragData1(value)
#else
#define sc_writeFragData1(value) sc_FragData1 = value
#endif
#if sc_FragDataCount < 3
vec4 sc_FragData2 = vec4(0.0);
#define sc_writeFragData2(value)
#else
#define sc_writeFragData2(value) sc_FragData2 = value
#endif
#if sc_FragDataCount < 4
vec4 sc_FragData3 = vec4(0.0);
#define sc_writeFragData3(value)
#else
#define sc_writeFragData3(value) sc_FragData3 = value
#endif
#define sc_writeFragData0(value) sc_FragData0 = value

#define sc_GetGlFragCoord() gl_FragCoord

// gl_LastFragData is only meaningful with framebuffer fetch; without it the
// fragment shader reads the screen texture instead (see std_fs.glsl).
mediump mat4 sc_ZeroFragData()
{
    return mat4(vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0));
}

#endif // FRAGMENT_SHADER

#if __VERSION__ > 100
#define SC_INTERPOLATION_FLAT flat
#define SC_INTERPOLATION_CENTROID centroid
#else
#define SC_INTERPOLATION_FLAT
#define SC_INTERPOLATION_CENTROID
#endif
