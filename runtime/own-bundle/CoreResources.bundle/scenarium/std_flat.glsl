// CoreProject independently written replacement for the engine's std_flat material.
//
// An unlit textured surface with an optional mask and projective shadows.
// The public uniforms and the NOTEXTURE/NOMASK/EMOCHECKERS/ENABLESHADOWS
// switches are the contract the engine's fallback material uses.
#define SC_USE_USER_DEFINED_VS_MAIN
#define STD_DISABLE_VERTEX_NORMAL
#define STD_DISABLE_VERTEX_TANGENT

#include <std.glsl>
#include <std_vs.glsl>
#include <std_fs.glsl>

#if defined(ENABLESHADOWS)
#include <std_shadows.glsl>
#endif

uniform vec4 mainColor;

#if !defined(NOTEXTURE)
uniform sampler2D mainTexture;
uniform mat3 mainTextureTransform;
#endif

#if !defined(NOMASK)
uniform sampler2D maskTexture;
uniform mat3 maskTextureTransform;
#endif

#ifdef VERTEX_SHADER

void main(void)
{
    sc_Vertex_t vertex = sc_LoadVertexAttributes();

#if !defined(EMOCHECKERS)
    #if defined(NOTEXTURE)
    vertex.texture0 = vec2(0.0);
    #else
    vertex.texture0 = (mainTextureTransform * vec3(vertex.texture0, 1.0)).xy;
    #endif
#endif

#if defined(NOMASK)
    vertex.texture1 = vec2(0.0);
#else
    vertex.texture1 = (maskTextureTransform * vec3(vertex.texture1, 1.0)).xy;
#endif

    sc_ProcessVertex(vertex);
}

#endif

#ifdef FRAGMENT_SHADER

void main(void)
{
    vec4 color = vec4(0.0);

#ifdef EMOCHECKERS
    float checker = abs(dot(step(vec2(0.5), fract(varTex0 * 2.0)), vec2(1.0)) - 1.0);
    color = vec4(checker, 0.0, checker, 1.0);
#else
    #ifdef NOTEXTURE
    color = mainColor;
    #else
    color = texture(mainTexture, varTex0) * mainColor;
    #endif
    #ifdef NOMASK
    float maskAlpha = 1.0;
    #else
    float maskAlpha = texture(maskTexture, varTex1).r;
    #endif
    color.a *= maskAlpha;
#endif

#if defined(ENABLESHADOWS)
    #if defined(sc_ProjectiveShadowsReceiver)
    color.rgb *= evaluateShadow();
    #endif
    #if defined(sc_ProjectiveShadowsCaster)
    color = evaluateShadowCasterColor(color);
    #endif
#endif

    gl_FragColor = color;
}

#endif
