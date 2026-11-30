// CoreProject independently written replacement for the engine's clear_screen shader.
#define SC_USE_USER_DEFINED_VS_MAIN
#define STD_DISABLE_VERTEX_NORMAL
#define STD_DISABLE_VERTEX_TANGENT
#define STD_DISABLE_VERTEX_TEXTURE0

#include <std.glsl>
#include <std_vs.glsl>
#include <std_fs.glsl>

uniform vec4 color;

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
    gl_FragColor = color;
}

#endif
