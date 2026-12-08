#include <algorithm>
#include "lensshader.h"

#include <unordered_set>
#include <vector>

namespace {

bool wordChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

int countWord(const std::string &text, const std::string &word) {
    int count = 0;
    for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) {
        bool left = at == 0 || !wordChar(text[at - 1]);
        bool right = at + word.size() >= text.size() || !wordChar(text[at + word.size()]);
        if (left && right) ++count;
    }
    return count;
}

// A Lens may declare a uniform a header it includes already declares (the original's
// compiler accepts the repeat; ANGLE refuses it). Keep the first declaration of each name.
std::string dropDuplicateUniforms(const std::string &source) {
    std::string out;
    std::unordered_set<std::string> seen;
    size_t a = 0;
    while (a < source.size()) {
        size_t b = source.find('\n', a);
        if (b == std::string::npos) b = source.size();
        const std::string line = source.substr(a, b - a);
        a = b + 1;
        size_t i = line.find_first_not_of(" \t");
        if (i != std::string::npos && line.compare(i, 7, "uniform") == 0 &&
            (line.size() <= i + 7 || !wordChar(line[i + 7]))) {
            size_t semi = line.find(';');
            if (semi != std::string::npos && line.find('[') == std::string::npos &&
                line.find_first_not_of(" \t", semi + 1) == std::string::npos) {
                size_t e = semi;
                while (e > i && (line[e - 1] == ' ' || line[e - 1] == '\t')) --e;
                size_t s = e;
                while (s > i && wordChar(line[s - 1])) --s;
                if (s < e && !seen.insert(line.substr(s, e - s)).second)
                    continue;
            }
        }
        out += line;
        out += '\n';
    }
    return out;
}

// Drops "in <type> <name>;" declarations whose name appears nowhere else.
std::string pruneUnusedInputs(const std::string &source) {
    std::string out;
    size_t a = 0;
    while (a < source.size()) {
        size_t b = source.find('\n', a);
        if (b == std::string::npos) b = source.size();
        std::string line = source.substr(a, b - a);
        a = b + 1;
        size_t i = line.find_first_not_of(" \t");
        bool drop = false;
        if (i != std::string::npos && line.compare(i, 3, "in ") == 0 && line.find('(') == std::string::npos) {
            size_t semi = line.find(';');
            if (semi != std::string::npos && line.find_first_not_of(" \t", semi + 1) == std::string::npos) {
                size_t e = semi;
                while (e > i && (line[e - 1] == ' ' || line[e - 1] == '\t')) --e;
                size_t s = e;
                while (s > i && wordChar(line[s - 1])) --s;
                if (s < e && countWord(source, line.substr(s, e - s)) == 1) drop = true;
            }
        }
        if (!drop) {
            out += line;
            out += '\n';
        }
    }
    return out;
}

} // namespace

std::pair<std::string, std::string> parsePassDefine(const std::string &text) {
    size_t a = text.find_first_not_of(" \t");
    if (a == std::string::npos) return {};
    size_t b = text.find_first_of(" \t", a);
    if (b == std::string::npos) return {text.substr(a), ""};
    size_t c = text.find_first_not_of(" \t", b);
    return {text.substr(a, b - a), c == std::string::npos ? "" : text.substr(c)};
}

LensShaderStage buildLensShaderStage(const std::string &shader, bool vertex, LensRenderingSpace space,
                                     const ShaderDefines &passDefines, const ShaderIncludeResolver &resolve) {
    ShaderDefines defines = {
        // The GLSL ES 3.00 environment the headers branch on.
        {"GL_ES", "1"},
        {"__VERSION__", "300"},
        {"GL_FRAGMENT_PRECISION_HIGH", "1"},
        {"sc_EnableFeatureLevelES3", "1"},
        {vertex ? "VERTEX_SHADER" : "FRAGMENT_SHADER", "1"},
        // Host-supplied settings. One color attachment, no stereo or instancing.
        {"sc_FragDataCount", "1"},
        {"sc_RenderingSpace", std::to_string(int(space))},
        // How depth is written. The headers compare sc_DepthBufferMode with these names and define
        // neither; left undefined, both read as 0, the comparison holds and every shader built
        // from them writes logarithmic depth, in front of everything drawn without them.
        {"SC_DEPTH_BUFFER_MODE_REGULAR", "0"},
        {"SC_DEPTH_BUFFER_MODE_LOGARITHMIC", "1"},
        // Wrap-mode numbering used by the compiled std2 headers.
        {"SOFTWARE_WRAP_MODE_DISABLED", "-1"},
        {"SOFTWARE_WRAP_MODE_CLAMP_TO_EDGE", "0"},
        {"SOFTWARE_WRAP_MODE_REPEAT", "1"},
        {"SOFTWARE_WRAP_MODE_MIRRORED_REPEAT", "2"},
        {"SOFTWARE_WRAP_MODE_CLAMP_TO_BORDER", "3"},
        // Older shaders reach explicit-LOD sampling through this extension name.
        {"GL_EXT_shader_texture_lod", "1"},
        {"texture2DLodEXT", "textureLod"},
    };
    // A pass drawn into two colour attachments says so itself.
    for (const auto &given : passDefines)
        if (given.first == "sc_FragDataCount")
            defines.erase(std::remove_if(defines.begin(), defines.end(), [](const auto &define) { return define.first == "sc_FragDataCount"; }),
                          defines.end());
    defines.insert(defines.end(), passDefines.begin(), passDefines.end());

    LensShaderStage stage;
    auto result = preprocessLensShader(shader, defines, resolve);
    if (!result.ok) {
        stage.error = result.error;
        return stage;
    }
    stage.source = "#version 300 es\n";
    for (const auto &extension : result.extensions) {
        // Core in ES 3.00; requiring them again fails on drivers that no longer list them.
        if (extension.find("GL_EXT_shader_texture_lod") != std::string::npos ||
            extension.find("GL_OES_standard_derivatives") != std::string::npos)
            continue;
        stage.source += extension + "\n";
    }
    stage.source += "precision highp sampler2DArray;\nprecision highp sampler3D;\n";
    stage.source += dropDuplicateUniforms(vertex ? pruneUnusedInputs(result.source) : result.source);
    stage.ok = true;
    return stage;
}

// The client's texture library takes the coordinate of a sample as `inout vec2 uv`. Newer
// Lenses pass it a computed value, which is not allowed for an inout parameter (this
// driver refuses it). This gives those sampling functions a plain `vec2 uv`: inside they
// work on their own copy, as they do with an lvalue. sc_TransformUV, which the library
// itself calls for its changed coordinate, is left alone.
std::string withPlainSampleCoordinates(const std::string &source)
{
    static const std::string from = "inout vec2 uv";
    std::string out = source;
    for (size_t at = out.find(from); at != std::string::npos; at = out.find(from, at + 1)) {
        const size_t line = out.rfind('\n', at);
        const std::string head = out.substr(line == std::string::npos ? 0 : line + 1, at - (line == std::string::npos ? 0 : line + 1));
        if (head.find("sc_TransformUV(") != std::string::npos)
            continue;
        out.replace(at, from.size(), "vec2 uv");
    }
    return out;
}
