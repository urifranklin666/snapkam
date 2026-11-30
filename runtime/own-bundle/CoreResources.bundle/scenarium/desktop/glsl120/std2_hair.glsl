#pragma once

#define SC_STD2 1
#define SC_ENABLE_VARYING_PACKING 1
#include <std_vs.glsl>
#include <std_fs.glsl>
#include <std2.glsl>

#ifdef VERTEX_SHADER
struct sc_HairVertex {
    vec4 position;
    vec3 normal;
    vec3 tangent;
    vec2 texture0;
    vec4 debugColor;
    int strandId;
};

#ifndef sc_HairFallbackMode
#define sc_HairFallbackMode 0
#endif
#ifndef sc_HairDebugMode
#define sc_HairDebugMode 0
#endif

float sc_HairRand(vec2 seed)
{
    return fract(sin(dot(seed, vec2(12.9898, 78.233))) * 43758.5);
}

// One hair vertex: a point on a strand is stored in the strand-data map.  The
// instance id picks the base strand, the clump mode and the noise seed; the
// point's y in the vertex position is its index along the strand.
sc_HairVertex sc_GenerateHairVertexInViewspace(sc_Vertex_t vertex)
{
    sc_HairVertex hair;
#if (!sc_HairFallbackMode)
    float instanceId = float(sc_GetLocalInstanceID());
    float perStrand = (1.0 + clumpInstanceCount) + hairstyleInstanceCount;
    float instanceCount = sc_StrandDataMapTextureSize.y * perStrand;
    float baseStrand = floor(instanceId / perStrand + 0.0001);
    float relative = instanceId - baseStrand * perStrand;
    bool singleClump = relative > 0.0 && relative <= clumpInstanceCount;
    bool multiClump = relative > clumpInstanceCount && relative < perStrand;

    vec2 last = vec2(sc_StrandDataMapTextureSize.x - 1.0, sc_StrandDataMapTextureSize.y - 1.0);
    vec2 stepUv = vec2(1.0 / last.x, 0.0);
    vec2 randomTerms = vec2(instanceId / instanceCount, (instanceCount - instanceId) / instanceCount);

    vec3 noise = vec3(0.0);
    noise.x = sc_HairRand(randomTerms.xx) * 2.0 - 1.0;
    noise.y = sc_HairRand(vec2(noise.x, randomTerms.x)) * 2.0 - 1.0;
    noise.z = sc_HairRand(vec2(noise.x, noise.y)) * 2.0 - 1.0;

    vec2 uv = vec2(vertex.position.y / last.x, baseStrand / last.y);
    bool notLast = vertex.position.y < last.x;
    bool notFirst = vertex.position.y > 0.0;
    vec3 point = sc_StrandDataMapTextureSampleView(uv).xyz;
    vec3 next = notLast ? sc_StrandDataMapTextureSampleView(uv + stepUv).xyz : point;
    vec3 previous = notFirst ? sc_StrandDataMapTextureSampleView(uv - stepUv).xyz : point;

    vec3 offset = vec3(0.0);
    vec3 offsetNext = vec3(0.0);
    vec3 offsetPrevious = vec3(0.0);
    vec2 neighbours = vec2(-1.0);

    if (multiClump) {
        neighbours.x = sc_StrandDataMapTextureSampleView(vec2(0.0, uv.y)).w;
        neighbours.y = sc_StrandDataMapTextureSampleView(vec2(stepUv.x, uv.y)).w;
        if (neighbours.x < 0.0 && neighbours.y < 0.0) {
            singleClump = true;
            multiClump = false;
        }
    }

    if (multiClump) {
        vec3 lerped = point;
        vec3 lerpedNext = next;
        vec3 lerpedPrevious = previous;
        if (neighbours.x >= 0.0) {
            vec2 otherUv = vec2(uv.x, neighbours.x / last.y);
            vec3 other = sc_StrandDataMapTextureSampleView(otherUv).xyz;
            float t = sc_HairRand(randomTerms);
            lerped = mix(lerped, other, t);
            if (notLast) {
                vec3 otherNext = sc_StrandDataMapTextureSampleView(otherUv + stepUv).xyz;
                lerpedNext = mix(lerpedNext, otherNext, t);
            }
            if (notFirst) {
                vec3 otherPrevious = sc_StrandDataMapTextureSampleView(otherUv - stepUv).xyz;
                lerpedPrevious = mix(lerpedPrevious, otherPrevious, t);
            }
        }
        if (neighbours.y >= 0.0) {
            vec2 otherUv = vec2(uv.x, neighbours.y / last.y);
            vec3 other = sc_StrandDataMapTextureSampleView(otherUv).xyz;
            float t = sc_HairRand(randomTerms.xx);
            lerped = mix(lerped, other, t);
            if (notLast) {
                vec3 otherNext = sc_StrandDataMapTextureSampleView(otherUv + stepUv).xyz;
                lerpedNext = mix(lerpedNext, otherNext, t);
            }
            if (notFirst) {
                vec3 otherPrevious = sc_StrandDataMapTextureSampleView(otherUv - stepUv).xyz;
                lerpedPrevious = mix(lerpedPrevious, otherPrevious, t);
            }
        }
        vec3 noiseOffset = noise * hairstyleNoise;
        offset = lerped - point + noiseOffset;
        offsetNext = lerpedNext - next + noiseOffset;
        offsetPrevious = lerpedPrevious - previous + noiseOffset;
    } else if (singleClump) {
        float tip = clumpTipScale < 0.0 ? clumpRadius * clumpTipScale : clumpTipScale;
        offset = noise * (clumpRadius + uv.x * tip);
        offsetNext = noise * (clumpRadius + (uv.x + stepUv.x) * tip);
        offsetPrevious = noise * (clumpRadius + (uv.x - stepUv.x) * tip);
    }

    point += offset;
    vec4 view = sc_ViewMatrixArray[sc_GetStereoViewIndex()] * vec4(point, 1.0);
    vec3 tangent = vec3(0.0);
    if (notLast) {
        vec4 viewNext = sc_ViewMatrixArray[sc_GetStereoViewIndex()] * vec4(next + offsetNext, 1.0);
        tangent = normalize(viewNext.xyz - view.xyz);
    }
    if (notFirst) {
        vec4 viewPrevious = sc_ViewMatrixArray[sc_GetStereoViewIndex()] * vec4(previous + offsetPrevious, 1.0);
        tangent += normalize(view.xyz - viewPrevious.xyz);
    }
    if (vertex.position.y > 0.0 && vertex.position.y < last.x)
        tangent *= 0.5;

    hair.tangent = tangent;
    vec3 binormal = vec3(tangent.y, -tangent.x, tangent.z);
    hair.normal = normalize(cross(tangent, binormal));
    vec2 side = view.xy + ((binormal.xy * vertex.position.x) * strandWidth)
                         * (1.0 - uv.x * strandTaper);
    view = vec4(side.x, side.y, view.z, view.w);
    hair.position = view;
    hair.texture0 = vec2(-vertex.position.x * 0.5 + 0.5, 1.0 - uv.x);
    hair.strandId = sc_GetLocalInstanceID();
    hair.debugColor = vec4(0.0);
#if (sc_HairDebugMode)
    hair.debugColor = multiClump ? vec4(1.0, 0.0, 0.0, 1.0)
                    : singleClump ? vec4(0.0, 0.0, 1.0, 1.0)
                    : vec4(0.0, 1.0, 0.0, 1.0);
#endif
#else
    vec4 view = sc_ModelViewMatrixArray[sc_GetStereoViewIndex()] * vec4(vertex.position.xyz, 1.0);
    vec4 viewNext = sc_ModelViewMatrixArray[sc_GetStereoViewIndex()] * vec4(positionNext, 1.0);
    vec4 viewPrevious = sc_ModelViewMatrixArray[sc_GetStereoViewIndex()] * vec4(positionPrevious, 1.0);
    vec3 tangent = vec3(0.0);
    float along = strandProperties.y;
    if (along < 1.0) tangent += normalize(viewNext.xyz - view.xyz);
    if (along > 0.0) tangent += normalize(view.xyz - viewPrevious.xyz);
    if (along > 0.0 && along < 1.0) tangent *= 0.5;
    hair.tangent = tangent;
    vec2 binormal = vec2(tangent.y, -tangent.x) * strandProperties.x;
    vec2 side = view.xy + ((binormal * strandWidth) * (1.0 - (1.0 - vertex.texture0.y) * strandTaper));
    hair.position = vec4(side, view.z, view.w);
    hair.normal = vec3(0.0);
    hair.texture0 = vertex.texture0;
    hair.strandId = int(strandProperties.w);
    hair.debugColor = vec4(0.0);
    hair.normal = vertex.normal;
#endif
    return hair;
}
#endif
