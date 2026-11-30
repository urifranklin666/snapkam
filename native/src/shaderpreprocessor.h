#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

// Resolves the preprocessor layer archived Lens shaders rely on: #include of
// engine headers, #pragma once, #define/#if conditionals, and the engine's
// multi-line "#macro NAME(args) ... #endmacro" blocks. The output contains no
// directives other than pass-through #pragma lines, so it does not depend on
// how strict the GL driver's own preprocessor is.
struct ShaderPreprocessResult {
    bool ok = false;
    std::string source;                  // GLSL body without #version
    std::vector<std::string> extensions; // "#extension ..." lines from active branches
    std::string error;
};

using ShaderIncludeResolver = std::function<bool(const std::string &name, std::string &text)>;
using ShaderDefines = std::vector<std::pair<std::string, std::string>>;

ShaderPreprocessResult preprocessLensShader(const std::string &source, const ShaderDefines &defines,
                                            const ShaderIncludeResolver &resolve);
