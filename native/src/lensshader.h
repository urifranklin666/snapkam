#pragma once

#include "shaderpreprocessor.h"

// Builds one GLSL ES 3.00 stage from an archived Lens shader. It supplies the
// defines the original engine sets before compilation, resolves the engine
// headers through `resolve`, and removes vertex inputs the shader never reads
// (std2 declares 18, more than the 16 attributes most drivers accept).
struct LensShaderStage {
    bool ok = false;
    std::string source;
    std::string error;
};

// How the draw positions its vertices; the engine selects this per render object.
enum class LensRenderingSpace { Object = 1, World = 2, Screen = 3, ScreenModelView = 4 };

LensShaderStage buildLensShaderStage(const std::string &shader, bool vertex, LensRenderingSpace space,
                                     const ShaderDefines &passDefines, const ShaderIncludeResolver &resolve);

// Splits a serialized pass define such as "PROJECTED_UV -2" into name and value.
std::pair<std::string, std::string> parsePassDefine(const std::string &text);

// A shader with the texture library's `inout vec2 uv` sample coordinates made plain `vec2 uv`,
// for Lenses that pass a computed value there. Tried only when a shader does not compile as written.
std::string withPlainSampleCoordinates(const std::string &source);
