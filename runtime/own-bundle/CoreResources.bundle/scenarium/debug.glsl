// CoreProject independently written replacement for the engine's debug shader.
#define SC_USE_USER_DEFINED_VS_MAIN
#define STD_ENABLE_VERTEX_COLOR
#define STD_DISABLE_VERTEX_NORMAL
#define STD_DISABLE_VERTEX_TANGENT
#define STD_DISABLE_VERTEX_TEXTURE0
#define STD_DISABLE_VERTEX_TEXTURE1

#include <std_vs.glsl>
#include <std_fs.glsl>

#ifdef VERTEX_SHADER

void main(void)
{
    sc_Vertex_t vertex = sc_LoadVertexAttributes();
    sc_ProcessVertex(vertex);
}

#endif

#ifdef FRAGMENT_SHADER

void main(void)
{
    gl_FragColor = varColor;
}

#endif
