#pragma once

// CoreProject independently written engine header: std_vs.glsl
//
// Vertex pipeline: attribute load, optional skinning and blend shapes, the
// object/world/screen transform, and the varyings the fragment stage reads.
// The entry points are the ones Lens shaders call:
//   sc_Vertex_t v = sc_LoadVertexAttributes();
//   v.position = ...; sc_ProcessVertex(v);
#include <std_shadows.glsl>
#include <std.glsl>

varying vec3 varPos;
varying vec4 varScreenPos;
varying vec2 varScreenTexturePos;

#ifndef STD_DISABLE_VERTEX_NORMAL
varying vec3 varNormal;
#endif
#ifndef STD_DISABLE_VERTEX_TANGENT
    #ifdef SC_STD2
        varying vec4 varTangent;
        #define varBitangentSign varTangent.w
    #elif SC_ENABLE_VARYING_PACKING
        varying vec4 varPackedTangent;
        #define varTangent varPackedTangent.xyz
        #define varBitangentSign varPackedTangent.w
    #else
        varying vec3 varTangent;
        varying float varBitangentSign;
    #endif
#endif

#if !defined(STD_DISABLE_VERTEX_TEXTURE0) && !defined(STD_DISABLE_VERTEX_TEXTURE1)
    #if SC_ENABLE_VARYING_PACKING
        varying vec4 varPackedTex;
        #define varTex0 varPackedTex.xy
        #define varTex1 varPackedTex.zw
    #else
        varying vec2 varTex0;
        varying vec2 varTex1;
    #endif
#elif !defined(STD_DISABLE_VERTEX_TEXTURE0)
varying vec2 varTex0;
#elif !defined(STD_DISABLE_VERTEX_TEXTURE1)
varying vec2 varTex1;
#endif

#ifdef STD_ENABLE_VERTEX_COLOR
varying vec4 varColor;
#endif

#if defined(UseViewSpaceDepthVariant) && (defined(sc_OITDepthGatherPass) || defined(sc_OITCompositingPass) || defined(sc_OITDepthBoundsPass))
varying float varViewSpaceDepth;
#endif

struct sc_Vertex_t {
    vec4 position;
#ifndef STD_DISABLE_VERTEX_NORMAL
    vec3 normal;
#endif
#ifndef STD_DISABLE_VERTEX_TANGENT
    vec3 tangent;
#endif
#ifndef STD_DISABLE_VERTEX_TEXTURE0
    vec2 texture0;
#endif
#ifndef STD_DISABLE_VERTEX_TEXTURE1
    vec2 texture1;
#endif
#ifdef STD_ENABLE_VERTEX_COLOR
    vec4 color;
#endif
};

#ifdef VERTEX_SHADER

attribute vec4 position;
#ifndef STD_DISABLE_VERTEX_NORMAL
attribute vec3 normal;
#endif
#ifndef STD_DISABLE_VERTEX_TANGENT
attribute vec4 tangent;
#endif
#ifndef STD_DISABLE_VERTEX_TEXTURE0
attribute vec2 texture0;
#endif
#ifndef STD_DISABLE_VERTEX_TEXTURE1
attribute vec2 texture1;
#endif
#ifdef STD_ENABLE_VERTEX_COLOR
attribute vec4 color;
#endif

#ifndef sc_DepthBufferMode
#define sc_DepthBufferMode SC_DEPTH_BUFFER_MODE_REGULAR
#endif

void setClipDistance(vec4 clipPosition)
{
#if (sc_StereoRenderingMode == sc_StereoRendering_InstancedClipped) && sc_StereoRendering_IsClipDistanceEnabled
    // The host supplies one plane per eye; the clip distance is the nearer
    // half-space.
    sc_ClipDistance0 = dot(clipPosition, sc_StereoClipPlanes[sc_StereoViewID]);
#endif
}

void sc_SetClipPosition(vec4 clipPosition)
{
    setClipDistance(clipPosition);
    gl_Position = clipPosition;
}

void setClipPosition(vec4 clipPosition)
{
    sc_SetClipPosition(clipPosition);
}

#ifdef scOutPos
#undef scOutPos
#endif
#define scOutPos(clipPosition) sc_SetClipPosition(clipPosition)

#ifdef sc_TAAEnabled
uniform vec2 sc_TAAJitterOffset;
#endif

#ifdef sc_SkinBonesCount
uniform vec4 sc_BoneMatrices[sc_SkinBonesCount * 3];
uniform mat3 sc_SkinBonesNormalMatrices[sc_SkinBonesCount];
attribute vec4 boneData;

vec3 skinPosition(int index, vec4 value)
{
    int base = 3 * index;
    return vec3(dot(sc_BoneMatrices[base], value),
                dot(sc_BoneMatrices[base + 1], value),
                dot(sc_BoneMatrices[base + 2], value));
}

void sc_SkinVertex(inout sc_Vertex_t vertex)
{
    // The x component stores the max-weighted index, not a weight; the three
    // fractions are y/z/w and x is whatever makes them sum to one.
    vec4 weights = vec4(1.0, fract(boneData.yzw));
    weights.x -= dot(weights.yzw, vec3(1.0));
    int a = int(boneData[0]);
    int b = int(boneData[1]);
    int c = int(boneData[2]);
    int d = int(boneData[3]);

    vec4 p = vertex.position;
    vertex.position.xyz = skinPosition(a, p) * weights.x + skinPosition(b, p) * weights.y
                        + skinPosition(c, p) * weights.z + skinPosition(d, p) * weights.w;
#ifndef STD_DISABLE_VERTEX_NORMAL
    vertex.normal = sc_SkinBonesNormalMatrices[a] * vertex.normal * weights.x
                  + sc_SkinBonesNormalMatrices[b] * vertex.normal * weights.y
                  + sc_SkinBonesNormalMatrices[c] * vertex.normal * weights.z
                  + sc_SkinBonesNormalMatrices[d] * vertex.normal * weights.w;
#endif
#ifndef STD_DISABLE_VERTEX_TANGENT
    vertex.tangent = sc_SkinBonesNormalMatrices[a] * vertex.tangent * weights.x
                   + sc_SkinBonesNormalMatrices[b] * vertex.tangent * weights.y
                   + sc_SkinBonesNormalMatrices[c] * vertex.tangent * weights.z
                   + sc_SkinBonesNormalMatrices[d] * vertex.tangent * weights.w;
#endif
}
#else
void sc_SkinVertex(inout sc_Vertex_t vertex) { }
#endif

#ifdef sc_VertexBlending
uniform vec4 weights0;
uniform vec4 weights1;
uniform vec4 weights2;
attribute vec3 blendShape0Pos;
attribute vec3 blendShape1Pos;
attribute vec3 blendShape2Pos;
attribute vec3 blendShape3Pos;
attribute vec3 blendShape4Pos;
#ifndef sc_VertexBlendingUseNormals
attribute vec3 blendShape5Pos;
#else
attribute vec3 blendShape0Normal;
attribute vec3 blendShape1Normal;
attribute vec3 blendShape2Normal;
#endif

void sc_BlendVertex(inout sc_Vertex_t vertex)
{
#ifndef sc_VertexBlendingUseNormals
    vertex.position.xyz += blendShape0Pos * weights0.x + blendShape1Pos * weights0.y
                         + blendShape2Pos * weights0.z + blendShape3Pos * weights0.w
                         + blendShape4Pos * weights1.x + blendShape5Pos * weights1.y;
#else
    vertex.position.xyz += blendShape0Pos * weights0.x + blendShape1Pos * weights0.y
                         + blendShape2Pos * weights0.z;
    vertex.normal += blendShape0Normal * weights0.x + blendShape1Normal * weights0.y
                   + blendShape2Normal * weights0.z;
#endif
}
#else
void sc_BlendVertex(inout sc_Vertex_t vertex) { }
#endif

vec4 sc_ObjectToScreen(vec4 objectPosition)
{
#if (sc_RenderingSpace == SC_RENDERING_SPACE_SCREEN)
    return objectPosition;
#elif (sc_RenderingSpace == SC_RENDERING_SPACE_WORLD)
    return sc_ViewProjectionMatrix * objectPosition;
#elif (sc_RenderingSpace == SC_RENDERING_SPACE_OBJECT)
    return sc_ModelViewProjectionMatrix * objectPosition;
#elif (sc_RenderingSpace == SC_RENDERING_SPACE_SCREEN_MV)
    return (sc_ModelViewMatrix * objectPosition) * vec4(1.0 / sc_Camera.aspect, 1.0, 1.0, 1.0);
#else
    #error Unknown rendering space
#endif
}

vec4 sc_ObjectToView(vec4 objectPosition)
{
#if (sc_RenderingSpace == SC_RENDERING_SPACE_SCREEN)
    return sc_ProjectionMatrixInverse * objectPosition;
#elif (sc_RenderingSpace == SC_RENDERING_SPACE_WORLD)
    return sc_ViewMatrix * objectPosition;
#elif (sc_RenderingSpace == SC_RENDERING_SPACE_OBJECT)
    return sc_ModelViewMatrix * objectPosition;
#else
    return objectPosition;
#endif
}

sc_Vertex_t sc_LoadVertexAttributes()
{
    sc_Vertex_t vertex;
    vertex.position = position;
#ifndef STD_DISABLE_VERTEX_NORMAL
    vertex.normal = normal;
#endif
#ifndef STD_DISABLE_VERTEX_TANGENT
    vertex.tangent = tangent.xyz;
#endif
#ifndef STD_DISABLE_VERTEX_TEXTURE0
    vertex.texture0 = texture0;
#endif
#ifndef STD_DISABLE_VERTEX_TEXTURE1
    vertex.texture1 = texture1;
#endif
#ifdef STD_ENABLE_VERTEX_COLOR
    vertex.color = color;
#endif
    return vertex;
}

vec4 applyDepthAlgorithm(vec4 screenPosition)
{
#if (sc_DepthBufferMode == SC_DEPTH_BUFFER_MODE_LOGARITHMIC)
    float coefficient = 2.0 / log2(sc_Camera.clipPlanes.y + 1.0);
    screenPosition.z = (log2(max(sc_Camera.clipPlanes.x, 1.0 + screenPosition.w)) * coefficient - 1.0)
                     * screenPosition.w;
#endif
    return screenPosition;
}

#ifndef SC_USE_USER_DEFINED_VERTEX_PROCESSING
void sc_ProcessVertex(sc_Vertex_t vertex)
{
    sc_BlendVertex(vertex);
    sc_SkinVertex(vertex);

    vec4 screenPosition = sc_ObjectToScreen(vertex.position);

#if (sc_RenderingSpace == SC_RENDERING_SPACE_SCREEN) || (sc_RenderingSpace == SC_RENDERING_SPACE_SCREEN_MV)
    varPos = screenPosition.xyz;
    #ifndef STD_DISABLE_VERTEX_NORMAL
    varNormal = vertex.normal;
    #endif
    #ifndef STD_DISABLE_VERTEX_TANGENT
    #ifdef SC_STD2
    varTangent = vec4(vertex.tangent, tangent.w);
    #else
    varTangent = vertex.tangent;
    #endif
    #endif
#elif (sc_RenderingSpace == SC_RENDERING_SPACE_WORLD)
    varPos = vertex.position.xyz;
    #ifndef STD_DISABLE_VERTEX_NORMAL
    varNormal = vertex.normal;
    #endif
    #ifndef STD_DISABLE_VERTEX_TANGENT
    #ifdef SC_STD2
    varTangent = vec4(vertex.tangent, tangent.w);
    #else
    varTangent = vertex.tangent;
    #endif
    #endif
#elif (sc_RenderingSpace == SC_RENDERING_SPACE_OBJECT)
    varPos = (sc_ModelMatrix * vertex.position).xyz;
    #ifndef STD_DISABLE_VERTEX_NORMAL
    varNormal = sc_NormalMatrix * vertex.normal;
    #endif
    #ifndef STD_DISABLE_VERTEX_TANGENT
    #ifdef SC_STD2
    varTangent = vec4(sc_NormalMatrix * vertex.tangent, tangent.w);
    #else
    varTangent = sc_NormalMatrix * vertex.tangent;
    #endif
    #endif
#else
    #error Unknown rendering space
#endif

#ifndef STD_DISABLE_VERTEX_NORMAL
    varNormal = normalize(varNormal);
#endif
#ifndef STD_DISABLE_VERTEX_TANGENT
    #ifdef SC_STD2
    varTangent.xyz = normalize(varTangent.xyz);
    #else
    varTangent = normalize(varTangent);
    varBitangentSign = tangent.w;
    #endif
#endif

#ifndef STD_DISABLE_VERTEX_TEXTURE0
    varTex0 = vertex.texture0;
#endif
#ifndef STD_DISABLE_VERTEX_TEXTURE1
    varTex1 = vertex.texture1;
#endif
#ifdef STD_ENABLE_VERTEX_COLOR
    varColor = vertex.color;
#endif

    varScreenPos = screenPosition;
    varScreenTexturePos = sc_ScreenCoordsGlobalToView(
        screenPosition.xy / screenPosition.w * 0.5 + vec2(0.5));

#ifdef sc_ProjectiveShadowsReceiver
    varShadowTex = getProjectedTexCoords(vertex.position);
#endif

#if defined(UseViewSpaceDepthVariant) && (defined(sc_OITDepthGatherPass) || defined(sc_OITCompositingPass) || defined(sc_OITDepthBoundsPass))
    varViewSpaceDepth = -sc_ObjectToView(vertex.position).z;
#endif

    screenPosition = applyDepthAlgorithm(screenPosition);
#if sc_TAAEnabled
    screenPosition.xy += sc_TAAJitterOffset * screenPosition.w;
#endif
    scOutPos(screenPosition);
}
#endif

#ifdef sc_EnableInstancing
float getInstanceRatio()
{
    return (sc_InstanceCount > 1.0) ? float(sc_LocalInstanceID) / (sc_InstanceCount - 1.0) : 0.0;
}
#else
float getInstanceRatio() { return 0.0; }
#endif

#endif // VERTEX_SHADER
