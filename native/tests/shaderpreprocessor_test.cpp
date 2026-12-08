#include "lensshader.h"

#include <cstdio>
#include <map>

static int failures = 0;
static std::string squash(const std::string &s) {
    std::string out;
    bool gap = false;
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '\n') { gap = !out.empty(); continue; }
        if (gap) out += ' ';
        gap = false;
        out += c;
    }
    return out;
}
static void expect(const char *name, const std::string &source, const std::string &want,
                   const ShaderDefines &defines = {}, const std::map<std::string, std::string> &files = {}) {
    auto r = preprocessLensShader(source, defines, [&](const std::string &n, std::string &t) {
        auto it = files.find(n);
        if (it == files.end()) return false;
        t = it->second;
        return true;
    });
    if (!r.ok || squash(r.source) != want) {
        ++failures;
        fprintf(stderr, "FAIL %s\n  want: %s\n  got:  %s%s\n", name, want.c_str(),
                r.ok ? squash(r.source).c_str() : "error: ", r.ok ? "" : r.error.c_str());
    }
}
static void expectError(const char *name, const std::string &source, const std::string &fragment) {
    auto r = preprocessLensShader(source, {}, nullptr);
    if (r.ok || r.error.find(fragment) == std::string::npos) {
        ++failures;
        fprintf(stderr, "FAIL %s: expected error containing '%s', got '%s'\n", name, fragment.c_str(), r.error.c_str());
    }
}

int main() {
    expect("object and function defines",
           "#define A 2\n#define ADD(x,y) (x+y)\nfloat v = ADD(A, ADD(1,A));", "float v = (2+(1+2));");
    expect("nested same macro in argument",
           "#define mod(x,y) (x-y*floor(x/y))\nmod(mod(a,b),c);", "((a-b*floor(a/b))-c*floor((a-b*floor(a/b))/c));");
    expect("self reference stops", "#define texture texture(1)\ntexture;", "texture(1);");
    expect("object macro naming a function macro", "#define F(x) [x]\n#define G F\nG(3);", "[3];");
    expect("call spanning lines", "#define F(x,y) x*y\nF(a,\n  b);", "a*b;");
    expect("conditionals with undefined names and stage",
           "#if defined VERTEX_SHADER\nvs\n#elif defined FRAGMENT_SHADER\nfs\n#endif\n#if UNKNOWN||(X==3&&!defined(Y))\nyes\n#else\nno\n#endif",
           "fs yes", {{"FRAGMENT_SHADER", ""}, {"X", "3"}});
    expect("empty define normalises to one",
           "#define FLAG\n#ifndef FLAG\n#define FLAG 0\n#elif FLAG==1\n#undef FLAG\n#define FLAG 1\n#endif\nFLAG", "1");
    expect("untaken elif is not evaluated", "#if 1\na\n#elif (\nb\n#endif", "a");
    expect("comments and continuations", "a /* x\n#define Q 1 */ b // #error no\n#define W 1 \\\n + 2\nW", "a b 1 + 2");
    expect("pragma once include", "#include <h.glsl>\n#include <h.glsl>\nH", "int once; 7", {},
           {{"h.glsl", "#pragma once\nint once;\n#define H 7\n"}});
    expect("block macro with directives and pasting",
           "#macro DECL(NAME, TYPE)\n  #ifndef NAME##Layout\n    #define NAME##Layout 0\n  #endif\n  #define NAME##Type kind_##TYPE\n"
           "  uniform TYPE NAME;\n#endmacro\nDECL(baseTex, sampler2D)\nbaseTexLayout baseTexType",
           "uniform sampler2D baseTex; 0 kind_sampler2D");
    expect("block macro reached through a define",
           "#macro INNER(N)\nuniform float N;\n#endmacro\n#define OUTER(N) INNER(N)\nOUTER(k)", "uniform float k;");
    expect("nested block macros overloaded by arity",
           "#macro DECL(S)\n#define S##One(uv) one(S, uv)\n#macro S##View(uv)\nS##One(uv)\n#endmacro\n#macro S##View(uv, i)\ntwo(S, uv, i)\n#endmacro\n#endmacro\n"
           "DECL(tex)\nvec4 a = texView(p); vec4 b = texView(p, 1);",
           "vec4 a = one(tex, p); vec4 b = two(tex, p, 1);");
    expect("inactive block macro is skipped", "#if 0\n#macro M(x)\n#if x\n#endif\n#endmacro\n#endif\nok", "ok");
    expect("version dropped, extension collected", "#version 100 sc_convert_to 300 es\n#extension GL_X : enable\nbody", "body");
    expect("numbers are not expanded", "#define e 9\n#define x 8\nfloat f = 1e-6 + 0x1e + e;", "float f = 1e-6 + 0x1e + 9;");
    expectError("active error", "#if 1\n#error stop here\n#endif", "stop here");
    expectError("missing include", "#include <nope.glsl>", "missing include nope.glsl");
    expectError("unterminated if", "#if 1\n", "unterminated");
    {
        const std::string shader = "#version 100 sc_convert_to 300 es\n#include <std.glsl>\n"
            "#if defined VERTEX_SHADER\nattribute vec4 position;\nattribute vec3 unusedNormal;\n"
            "void main(){\n#if sc_RenderingSpace==3\ngl_Position=position;\n#else\n#error space\n#endif\n}\n"
            "#elif defined FRAGMENT_SHADER\n#ifdef TINT\nout vec4 c; void main(){ c=vec4(TINT, SOFTWARE_WRAP_MODE_MIRRORED_REPEAT); }\n#endif\n#endif\n";
        auto resolve = [](const std::string &n, std::string &t) {
            if (n != "std.glsl") return false;
            t = "#pragma once\n#ifdef sc_EnableFeatureLevelES3\n#define attribute in\n#endif\n";
            return true;
        };
        auto vs = buildLensShaderStage(shader, true, LensRenderingSpace::Screen, {}, resolve);
        if (!vs.ok || squash(vs.source) != "#version 300 es precision highp sampler2DArray; precision highp sampler3D; in vec4 position; void main(){ gl_Position=position; }") {
            ++failures;
            fprintf(stderr, "FAIL vertex stage: %s%s\n", squash(vs.source).c_str(), vs.error.c_str());
        }
        auto fs = buildLensShaderStage(shader, false, LensRenderingSpace::Screen, {parsePassDefine("TINT  0.5")}, resolve);
        if (!fs.ok || fs.source.find("c=vec4(0.5, 2);") == std::string::npos) {
            ++failures;
            fprintf(stderr, "FAIL fragment stage: %s%s\n", squash(fs.source).c_str(), fs.error.c_str());
        }
        auto bad = buildLensShaderStage(shader, true, LensRenderingSpace::Object, {}, resolve);
        if (bad.ok || bad.error.find("#error space") == std::string::npos) {
            ++failures;
            fprintf(stderr, "FAIL stage error: %s\n", bad.error.c_str());
        }
    }
    {
        // A Lens may declare a uniform its header also declares; the compile keeps one.
        const std::string shader = "#include <std.glsl>\nuniform mat3 sc_ScreenTextureTransform;\nvoid main(){}\n";
        auto resolve = [](const std::string &n, std::string &t) {
            if (n != "std.glsl") return false;
            t = "uniform mat3 sc_ScreenTextureTransform;\n";
            return true;
        };
        auto vs = buildLensShaderStage(shader, true, LensRenderingSpace::Screen, {}, resolve);
        int count = 0;
        for (size_t at = vs.source.find("uniform mat3 sc_ScreenTextureTransform"); at != std::string::npos;
             at = vs.source.find("uniform mat3 sc_ScreenTextureTransform", at + 1))
            ++count;
        if (!vs.ok || count != 1) {
            ++failures;
            fprintf(stderr, "FAIL duplicate uniform: %d declarations, %s%s\n", count, vs.source.c_str(), vs.error.c_str());
        }
    }
    {
        // The library's sampling functions lose `inout` on their coordinate; sc_TransformUV keeps it.
        const std::string library = "vec2 sc_TransformUV(inout vec2 uv,bool t)\n{ return uv; }\n"
                                    "vec4 sc_SampleTexture(sampler2D s,inout vec2 uv,bool t)\n{ sc_TransformUV(uv,t); return vec4(uv,0.0,1.0); }\n";
        const std::string plain = withPlainSampleCoordinates(library);
        if (plain.find("vec2 sc_TransformUV(inout vec2 uv,bool t)") == std::string::npos ||
            plain.find("vec4 sc_SampleTexture(sampler2D s,vec2 uv,bool t)") == std::string::npos) {
            ++failures;
            fprintf(stderr, "FAIL plain sample coordinates: %s\n", plain.c_str());
        }
        if (withPlainSampleCoordinates("void main(){}") != "void main(){}") {
            ++failures;
            fprintf(stderr, "FAIL a shader without the library is left as it is\n");
        }
    }
    if (failures) return 1;
    return 0;
}
