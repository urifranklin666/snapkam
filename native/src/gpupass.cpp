#include "lensshader.h"
#include "gpupass.h"

#include <QCryptographicHash>
#include <QFile>
#include <GLES3/gl3.h>
#include <algorithm>
#include <array>
#include <vector>

struct GpuPassRunner::Program {
    struct Uniform {
        QString name;
        GLint location;
        GLenum type;
        GLint size;
    };
    GLuint id = 0;
    QList<Uniform> uniforms;
    GLint colorAttribute = -1;
    bool hairAttributes = false; // reads positionNext, positionPrevious, strandProperties (slots 6 to 8)
    bool writesSecond = false;   // its fragment shader writes a second colour output
};

namespace {

// Serialized blend mode to engine define and hardware blend state.
// Verified against the original client's output through the CPU reference:
//   6  Disabled          (lookup pass)
//   10 MultiplyOriginal  (vignette: the shader outputs mix(1, rgb, a), blended as dst * src)
//   7  Add               (lip gloss in Lens 44287560882: the shader leaves rgb unscaled, so
//                         alpha must scale it in the blend; with ONE, ONE the face turned white)
// The other rows follow the Lens Studio BlendMode numbering and are not yet
// checked against a reference render.
struct BlendRule {
    int mode;
    const char *define;
    GLenum equation, source, destination;
    bool enabled;
};
const BlendRule blendRules[] = {
    {0, "sc_BlendMode_Normal", GL_FUNC_ADD, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, true},
    {1, "sc_BlendMode_Multiply", GL_FUNC_ADD, GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA, true},
    {2, "sc_BlendMode_AddWithAlphaFactor", GL_FUNC_ADD, GL_SRC_ALPHA, GL_ONE, true},
    {3, "sc_BlendMode_Screen", GL_FUNC_ADD, GL_ONE, GL_ONE_MINUS_SRC_COLOR, true},
    {4, "sc_BlendMode_PremultipliedAlpha", GL_FUNC_ADD, GL_ONE, GL_ONE_MINUS_SRC_ALPHA, true},
    {6, "sc_BlendMode_Disabled", GL_FUNC_ADD, GL_ONE, GL_ZERO, false},
    // Alpha test: no blending; the shader discards what falls under its threshold.
    {8, "sc_BlendMode_AlphaTest", GL_FUNC_ADD, GL_ONE, GL_ZERO, false},
    // Coloured glass: the shader reads what is behind it itself (getFramebufferColor)
    // and writes the finished colour, so nothing is blended. Number 9 by the
    // client's order of modes (5 is alpha to coverage, which no local Lens uses).
    {9, "sc_BlendMode_ColoredGlass", GL_FUNC_ADD, GL_ONE, GL_ZERO, false},
    {7, "sc_BlendMode_Add", GL_FUNC_ADD, GL_SRC_ALPHA, GL_ONE, true},
    {10, "sc_BlendMode_MultiplyOriginal", GL_FUNC_ADD, GL_DST_COLOR, GL_ZERO, true},
    {11, "sc_BlendMode_Min", GL_MIN, GL_ONE, GL_ONE, true},
    {12, "sc_BlendMode_Max", GL_MAX, GL_ONE, GL_ONE, true},
    {13, "sc_BlendMode_PremultipliedAlphaHardware", GL_FUNC_ADD, GL_ONE, GL_ONE_MINUS_SRC_ALPHA, true},
};

const BlendRule *blendRule(int mode)
{
    for (const auto &rule : blendRules)
        if (rule.mode == mode)
            return &rule;
    return nullptr;
}

const char *blendDefine(int mode)
{
    const auto *rule = blendRule(mode);
    return rule ? rule->define : nullptr;
}

bool applyBlendState(int mode)
{
    const auto *rule = blendRule(mode);
    if (!rule)
        return false;
    if (!rule->enabled) {
        glDisable(GL_BLEND);
        return true;
    }
    glEnable(GL_BLEND);
    glBlendEquation(rule->equation);
    glBlendFunc(rule->source, rule->destination);
    return true;
}

GLuint compileStage(GLenum type, const std::string &source, QString &error, bool again = true)
{
    const GLuint shader = glCreateShader(type);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok)
        return shader;
    // Only a shader that did not compile as written is changed, so every other one is as it was.
    if (again) {
        const std::string plain = withPlainSampleCoordinates(source);
        if (plain != source) {
            QString second;
            if (const GLuint retried = compileStage(type, plain, second, false)) {
                glDeleteShader(shader);
                return retried;
            }
        }
    }
    char log[4096];
    GLsizei length = 0;
    glGetShaderInfoLog(shader, sizeof log, &length, log);
    // SNAPCAM_SHADER_DUMP names a file that gets the source of a shader that does not compile, for reading the error's line.
    if (const QByteArray dump = qgetenv("SNAPCAM_SHADER_DUMP"); !dump.isEmpty()) {
        QFile file(QString::fromLocal8Bit(dump));
        if (file.open(QIODevice::WriteOnly))
            file.write(source.data(), qint64(source.size()));
    }
    error = QStringLiteral("%1 shader: %2").arg(type == GL_VERTEX_SHADER ? "Vertex" : "Fragment",
                                                QString::fromUtf8(log, length).trimmed());
    glDeleteShader(shader);
    return 0;
}

GLint wrapMode(int mode)
{
    return mode == 1 ? GL_REPEAT : mode == 2 ? GL_MIRRORED_REPEAT : GL_CLAMP_TO_EDGE;
}

bool levelGlowPictures = false;

// A picture with no transparency that a Lens adds to the frame (flames, sparks, glows) should
// be black where nothing glows. Many are only nearly black there, and the leftover shows as a
// faint box the size of the picture, in the original client as well. When the picture's rim is
// evenly dark but not black, that level is taken off the whole picture. A picture whose rim is
// black already, or has something bright on it, is left alone.
QImage withBlackGround(const QImage &image)
{
    if (image.isNull() || image.hasAlphaChannel() || image.width() < 16 || image.height() < 16)
        return image;
    QImage pixels = image.convertToFormat(QImage::Format_RGBA8888);
    const int rim = std::max(2, std::min(pixels.width(), pixels.height()) / 100);
    std::array<std::array<int, 256>, 3> counts{};
    int sampled = 0;
    for (int y = 0; y < pixels.height(); ++y) {
        const uchar *row = pixels.constScanLine(y);
        const bool whole = y < rim || y >= pixels.height() - rim;
        for (int x = 0; x < pixels.width(); ++x) {
            if (!whole && x >= rim && x < pixels.width() - rim) {
                x = pixels.width() - rim - 1; // jump over the inside of the row
                continue;
            }
            for (int c = 0; c < 3; ++c)
                ++counts[size_t(c)][row[x * 4 + c]];
            ++sampled;
        }
    }
    std::array<int, 3> floor{};
    int highest = 0;
    for (int c = 0; c < 3; ++c) {
        int seen = 0, level = 0;
        while (level < 255 && seen + counts[size_t(c)][size_t(level)] < sampled * 99 / 100)
            seen += counts[size_t(c)][size_t(level++)];
        floor[size_t(c)] = level;
        highest = std::max(highest, level);
    }
    if (highest < 4 || highest > 56)
        return image;
    std::array<std::array<uchar, 256>, 3> levelled;
    for (int c = 0; c < 3; ++c) {
        const int from = floor[size_t(c)] + 2;
        for (int v = 0; v < 256; ++v)
            levelled[size_t(c)][size_t(v)] = uchar(v <= from ? 0 : (v - from) * 255 / (255 - from));
    }
    for (int y = 0; y < pixels.height(); ++y) {
        uchar *row = pixels.scanLine(y);
        for (int x = 0; x < pixels.width(); ++x)
            for (int c = 0; c < 3; ++c)
                row[x * 4 + c] = levelled[size_t(c)][row[x * 4 + c]];
    }
    return pixels;
}

// A segmentation mask's provider can ask for a feathered edge. The original's
// guided filter is not reproduced; a down/up scale gives the soft edge the
// material expects, with the sharpness choosing how wide it is.
QImage featherMask(const QImage &image, float sharpness)
{
    if (image.isNull() || sharpness < 0)
        return image;
    const float clamped = std::min(1.0f, std::max(0.0f, sharpness));
    const int factor = std::max(1, int(2.0f + (1.0f - clamped) * 14.0f));
    if (factor <= 1 || image.width() <= factor || image.height() <= factor)
        return image;
    const QSize small(std::max(1, image.width() / factor), std::max(1, image.height() / factor));
    return image.scaled(small, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                .scaled(image.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

// Uploads with the bottom row first, the origin the engine's textures use.
GLuint uploadTexture(const QImage &image, int filter, int wrapU, int wrapV, bool mipmaps, const QList<QImage> &levels = {})
{
    const QImage pixels = image.convertToFormat(QImage::Format_RGBA8888).flipped(Qt::Vertical);
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, pixels.bytesPerLine() / 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pixels.width(), pixels.height(), 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 pixels.constBits());
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    // Smaller copies are made only when the Lens asks for them. Filtering mode 2 (trilinear) without
    // them is plain linear: a colour table read in tiles (lookup.lsmat, 256 by 16) jumps a tile's
    // width where blue crosses a step, and a smaller copy picked there speckles every such line.
    const bool mips = mipmaps || !levels.isEmpty();
    if (!levels.isEmpty()) {
        for (int level = 0; level < levels.size(); ++level) {
            const QImage smaller = levels[level].convertToFormat(QImage::Format_RGBA8888).flipped(Qt::Vertical);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, smaller.bytesPerLine() / 4);
            glTexImage2D(GL_TEXTURE_2D, level + 1, GL_RGBA8, smaller.width(), smaller.height(), 0, GL_RGBA, GL_UNSIGNED_BYTE, smaller.constBits());
        }
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, int(levels.size()));
    } else if (mips) {
        glGenerateMipmap(GL_TEXTURE_2D);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter == 0 ? GL_NEAREST : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                    filter == 0 ? GL_NEAREST : mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrapMode(wrapU));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrapMode(wrapV));
    return texture;
}

GLuint uploadCompressed(const GpuTexture &source)
{
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    const GLenum format = source.compressedAlpha ? GL_COMPRESSED_RGBA8_ETC2_EAC : GL_COMPRESSED_RGB8_ETC2;
    int width = source.compressedSize.width(), height = source.compressedSize.height();
    for (int level = 0; level < source.compressedLevels.size(); ++level) {
        const auto &data = source.compressedLevels[level];
        glCompressedTexImage2D(GL_TEXTURE_2D, level, format, width, height, 0, data.size(), data.constData());
        width = std::max(1, width / 2);
        height = std::max(1, height / 2);
    }
    const bool mips = source.compressedLevels.size() > 1;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, source.compressedLevels.size() - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, source.filter == 0 ? GL_NEAREST : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                    source.filter == 0 ? GL_NEAREST : mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrapMode(source.wrapU));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrapMode(source.wrapV));
    return texture;
}

struct Target {
    GLuint framebuffer = 0, texture = 0, depth = 0;
    QSize size; // its own: a render target may be smaller than the frame
    // 3D draws need a depth buffer; targets that never see one do without.
    void ensureDepth(QSize size)
    {
        if (depth)
            return;
        glGenRenderbuffers(1, &depth);
        glBindRenderbuffer(GL_RENDERBUFFER, depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, size.width(), size.height());
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
        glDepthMask(GL_TRUE);
        glClearDepthf(1);
        glClear(GL_DEPTH_BUFFER_BIT);
        glDepthMask(GL_FALSE);
    }
    void create(QSize given)
    {
        size = given;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size.width(), size.height(), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    }
    void destroy()
    {
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteTextures(1, &texture);
        if (depth)
            glDeleteRenderbuffers(1, &depth);
    }
};

void setFloats(GLint location, GLenum type, const QList<float> &v)
{
    auto at = [&](int i) { return i < v.size() ? v[i] : 0.0f; };
    switch (type) {
    case GL_FLOAT: glUniform1f(location, at(0)); break;
    case GL_FLOAT_VEC2: glUniform2f(location, at(0), at(1)); break;
    case GL_FLOAT_VEC3: glUniform3f(location, at(0), at(1), at(2)); break;
    case GL_FLOAT_VEC4: glUniform4f(location, at(0), at(1), at(2), at(3)); break;
    case GL_INT:
    case GL_BOOL: glUniform1i(location, int(at(0))); break;
    case GL_INT_VEC2:
    case GL_BOOL_VEC2: glUniform2i(location, int(at(0)), int(at(1))); break;
    case GL_FLOAT_MAT3:
        if (v.size() == 9) glUniformMatrix3fv(location, 1, GL_FALSE, v.constData());
        break;
    case GL_FLOAT_MAT4:
        if (v.size() == 16) glUniformMatrix4fv(location, 1, GL_FALSE, v.constData());
        break;
    default: break;
    }
}

bool isSampler(GLenum type)
{
    return type == GL_SAMPLER_2D || type == GL_SAMPLER_2D_ARRAY || type == GL_SAMPLER_3D || type == GL_SAMPLER_CUBE;
}

} // namespace

GpuPassRunner::GpuPassRunner() = default;

GpuPassRunner::~GpuPassRunner()
{
    if (!context.makeCurrent())
        return;
    discardFrame();
    for (auto *entry : std::as_const(programs)) {
        glDeleteProgram(entry->id);
        delete entry;
    }
    for (const auto &cached : std::as_const(textureCache))
        glDeleteTextures(1, &cached.texture);
    glDeleteProgram(maskProgram);
    glDeleteProgram(warpProgram);
    glDeleteProgram(liquifyProgram);
    glDeleteProgram(insetProgram);
    if (insetArray)
        glDeleteVertexArrays(1, &insetArray);
    if (insetBuffer)
        glDeleteBuffers(1, &insetBuffer);
    if (insetIndexBuffer)
        glDeleteBuffers(1, &insetIndexBuffer);
    glDeleteBuffers(1, &warpBuffer);
    glDeleteBuffers(1, &warpIndices);
    glDeleteVertexArrays(1, &warpArray);
    glDeleteBuffers(1, &quadBuffer);
    glDeleteVertexArrays(1, &quad);
    glDeleteBuffers(1, &meshBuffer);
    glDeleteBuffers(1, &meshIndices);
    glDeleteVertexArrays(1, &meshArray);
}

bool GpuPassRunner::init(const QString &scenarium, QString &error)
{
    if (!QFile::exists(scenarium + "/std.glsl") || !QFile::exists(scenarium + "/desktop/glsl120/std2.glsl")) {
        error = QStringLiteral("Engine shader headers not found in %1.").arg(scenarium);
        return false;
    }
    headerRoot = scenarium;
    if (!context.create(error))
        return false;

    // Full-screen quad in clip space. Attribute slots follow the engine's reflection table.
    static const float vertices[] = {
        // position xyzw        normal xyz   tangent xyzw   texture0   texture1
        -1, -1, 0, 1,   0, 0, 1,   1, 0, 0, 1,   0, 0,   0, 0,
         1, -1, 0, 1,   0, 0, 1,   1, 0, 0, 1,   1, 0,   1, 0,
        -1,  1, 0, 1,   0, 0, 1,   1, 0, 0, 1,   0, 1,   0, 1,
         1,  1, 0, 1,   0, 0, 1,   1, 0, 0, 1,   1, 1,   1, 1,
    };
    glGenVertexArrays(1, &quad);
    glBindVertexArray(quad);
    glGenBuffers(1, &quadBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, quadBuffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof vertices, vertices, GL_STATIC_DRAW);
    const GLsizei stride = 15 * sizeof(float);
    const int sizes[] = {4, 3, 4, 2, 2};
    const auto layout = [&] {
        size_t offset = 0;
        for (int i = 0; i < 5; ++i) {
            glEnableVertexAttribArray(i);
            glVertexAttribPointer(i, sizes[i], GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void *>(offset));
            offset += sizes[i] * sizeof(float);
        }
    };
    layout();
    // Meshes use the same vertex layout, refilled for each draw.
    glGenVertexArrays(1, &meshArray);
    glBindVertexArray(meshArray);
    glGenBuffers(1, &meshBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, meshBuffer);
    layout();
    glGenBuffers(1, &meshIndices);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, meshIndices);
    glBindVertexArray(quad);
    return true;
}

GpuPassRunner::Program *GpuPassRunner::program(const GpuPass &pass, QString &error, int space)
{
    ShaderDefines defines = pass.defines;
    bool hasBlendDefine = false;
    for (const auto &define : defines)
        hasBlendDefine = hasBlendDefine || define.first.rfind("sc_BlendMode_", 0) == 0;
    if (!hasBlendDefine) {
        const char *name = blendDefine(pass.blendMode);
        if (!name) {
            error = QStringLiteral("Unsupported blend mode %1.").arg(pass.blendMode);
            return nullptr;
        }
        defines.push_back({name, "1"});
    }
    if (twoOutputs)
        defines.push_back({"sc_FragDataCount", "2"});
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(pass.shader);
    const char spaceKey = char('0' + space);
    hash.addData(QByteArrayView(&spaceKey, 1));
    for (const auto &define : defines) {
        hash.addData(QByteArrayView(define.first.data(), qsizetype(define.first.size())));
        hash.addData(QByteArrayView("=", 1));
        hash.addData(QByteArrayView(define.second.data(), qsizetype(define.second.size())));
        hash.addData(QByteArrayView(";", 1));
    }
    const QByteArray key = hash.result();
    if (auto *cached = programs.value(key))
        return cached;

    const auto resolve = [this](const std::string &name, std::string &text) {
        for (const auto &directory : {headerRoot + "/desktop/glsl120/", headerRoot + "/"}) {
            QFile file(directory + QString::fromStdString(name));
            if (name.find('/') == std::string::npos && file.open(QIODevice::ReadOnly)) {
                text = file.readAll().toStdString();
                return true;
            }
        }
        return false;
    };
    // Post effects draw a clip-space quad, which is the engine's screen rendering
    // space (3). 3D visuals name their own.
    const std::string source = pass.shader.toStdString();
    const auto vertex = buildLensShaderStage(source, true, LensRenderingSpace(space), defines, resolve);
    const auto fragment = buildLensShaderStage(source, false, LensRenderingSpace(space), defines, resolve);
    if (!vertex.ok || !fragment.ok) {
        error = QStringLiteral("Shader preprocessing failed: %1")
                    .arg(QString::fromStdString(vertex.ok ? fragment.error : vertex.error));
        return nullptr;
    }
    const GLuint vs = compileStage(GL_VERTEX_SHADER, vertex.source, error);
    const GLuint fs = vs ? compileStage(GL_FRAGMENT_SHADER, fragment.source, error) : 0;
    if (!fs) {
        if (vs)
            glDeleteShader(vs);
        return nullptr;
    }
    const GLuint id = glCreateProgram();
    glAttachShader(id, vs);
    glAttachShader(id, fs);
    static const char *const attributes[] = {"position", "normal", "tangent", "texture0", "texture1"};
    for (GLuint i = 0; i < 5; ++i)
        glBindAttribLocation(id, i, attributes[i]);
    glBindAttribLocation(id, 5, "color");
    // A hair shader's own inputs get slots of their own (some hair shaders also read the
    // normal, tangent and colour, and two inputs in use may not share a slot). A wig's mesh
    // (lenshair.h) carries them where other meshes have normal, tangent and colour.
    glBindAttribLocation(id, 6, "positionNext");
    glBindAttribLocation(id, 7, "positionPrevious");
    glBindAttribLocation(id, 8, "strandProperties");
    glLinkProgram(id);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(id, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        GLsizei length = 0;
        glGetProgramInfoLog(id, sizeof log, &length, log);
        error = QStringLiteral("Shader link: %1").arg(QString::fromUtf8(log, length).trimmed());
        glDeleteProgram(id);
        return nullptr;
    }
    auto *entry = new Program;
    entry->id = id;
    entry->colorAttribute = glGetAttribLocation(id, "color");
    entry->hairAttributes = glGetAttribLocation(id, "strandProperties") >= 0;
    // The library always defines sc_writeFragData1; a shader that uses it names it a second time.
    {
        const std::string &text = fragment.source;
        const auto first = text.find("sc_writeFragData1(");
        entry->writesSecond = first != std::string::npos && text.find("sc_writeFragData1(", first + 1) != std::string::npos;
        // Older shaders assign the output themselves (the library's own assignment is "sc_FragData1=col;").
        for (auto at = text.find("sc_FragData1="); at != std::string::npos && !entry->writesSecond; at = text.find("sc_FragData1=", at + 1))
            entry->writesSecond = text.compare(at, 17, "sc_FragData1=col;") != 0;
    }
    GLint count = 0;
    glGetProgramiv(id, GL_ACTIVE_UNIFORMS, &count);
    for (GLint i = 0; i < count; ++i) {
        char name[256];
        GLsizei length = 0;
        GLint size = 0;
        GLenum type = 0;
        glGetActiveUniform(id, i, sizeof name, &length, &size, &type, name);
        QString text = QString::fromUtf8(name, length);
        if (text.endsWith("[0]"))
            text.chop(3);
        entry->uniforms.append({text, glGetUniformLocation(id, name), type, size});
    }
    programs.insert(key, entry);
    return entry;
}

struct GpuPassRunner::Frame {
    QSize size;
    GLuint camera = 0;
    Target screen;
    // Copies of smaller render targets, by size: a pass reads what it overwrites through a
    // copy the size of its target (`screen` is the one for targets of the frame's size).
    QHash<quint64, Target> copies;
    Target &copyFor(QSize wanted)
    {
        if (wanted == size)
            return screen;
        const quint64 key = (quint64(wanted.width()) << 32) | quint64(wanted.height());
        auto found = copies.find(key);
        if (found == copies.end()) {
            Target made;
            made.create(wanted);
            found = copies.insert(key, made);
        }
        return *found;
    }
    QHash<QString, Target> targets;
    QString current;
    QString second; // the render target on the current target's second colour attachment, if any
    bool single = false; // runPostEffects: every render target texture reads the one frame
    bool ended = false;  // kept by endFrame for its render targets
    Target beforeMask;   // the current target as it was at beginMask
    bool masking = false;
    QList<GLuint> temporary;
};

void GpuPassRunner::discardFrame()
{
    if (!frame)
        return;
    glDeleteTextures(frame->temporary.size(), frame->temporary.constData());
    glDeleteTextures(1, &frame->camera);
    frame->screen.destroy();
    for (auto &copy : frame->copies)
        copy.destroy();
    if (frame->beforeMask.framebuffer)
        frame->beforeMask.destroy();
    for (auto &target : frame->targets)
        target.destroy();
    delete frame;
    frame = nullptr;
}

bool GpuPassRunner::beginFrame(const QImage &image, const QStringList &targets, QString &error, const QHash<QString, QSize> &sizes)
{
    unset.clear();
    if (image.isNull() || !context.makeCurrent()) {
        error = QStringLiteral("No frame or GPU context.");
        return false;
    }
    if (frame && !(frame->ended && frame->size == image.size()))
        discardFrame();
    if (!frame) {
        frame = new Frame;
        frame->size = image.size();
        frame->screen.create(frame->size);
    }
    ++frameNumber;
    for (auto it = textureCache.begin(); it != textureCache.end();) {
        if (frameNumber - it->lastUsed > 90) {
            glDeleteTextures(1, &it->texture);
            it = textureCache.erase(it);
        } else {
            ++it;
        }
    }
    frame->ended = false;
    frame->single = false;
    frame->current.clear();
    glBindVertexArray(quad);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glColorMask(true, true, true, true);
    frame->camera = uploadTexture(image, 1, 0, 0, false);
    // Every target has the frame's size and starts transparent black.
    glClearColor(0, 0, 0, 0);
    for (const QString &uid : targets) {
        // A target keeps the frame's size unless the Lens gives it one of its own.
        const QSize given = sizes.value(uid);
        const QSize wanted = given.width() > 0 && given.height() > 0 && given.width() <= 4096 && given.height() <= 4096 ? given : frame->size;
        if (frame->targets.contains(uid)) {
            if (frame->targets[uid].size == wanted)
                continue;
            frame->targets[uid].destroy();
            frame->targets.remove(uid);
        }
        Target target;
        target.create(wanted);
        glClear(GL_COLOR_BUFFER_BIT);
        frame->targets.insert(uid, target);
    }
    return true;
}

bool GpuPassRunner::selectTarget(const QString &uid, const LensTargetStart *start, QString &error)
{
    if (!frame || !frame->targets.contains(uid)) {
        error = QStringLiteral("Unknown render target %1.").arg(uid);
        return false;
    }
    frame->current = uid;
    if (!start || start->kind == LensTargetStart::Kind::Keep)
        return true;
    const Target &target = frame->targets[uid];
    const int w = target.size.width(), h = target.size.height();
    glColorMask(true, true, true, true);
    if (start->kind == LensTargetStart::Kind::Color) {
        glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
        glClearColor(start->color[0], start->color[1], start->color[2], start->color[3]);
        glClear(GL_COLOR_BUFFER_BIT);
        return true;
    }
    GLuint source = 0;
    QSize sourceSize = frame->size;
    if (start->kind == LensTargetStart::Kind::Camera) {
        source = frame->camera;
    } else if (start->kind == LensTargetStart::Kind::Target && frame->targets.contains(start->target)) {
        source = frame->targets[start->target].texture;
        sourceSize = frame->targets[start->target].size;
    }
    if (!source) {
        error = start->kind == LensTargetStart::Kind::Target
                    ? QStringLiteral("Unknown input render target %1.").arg(start->target)
                    : QStringLiteral("Unsupported input texture (%1).").arg(start->detail);
        return false;
    }
    GLuint reader = 0;
    glGenFramebuffers(1, &reader);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, reader);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, source, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target.framebuffer);
    glBlitFramebuffer(0, 0, sourceSize.width(), sourceSize.height(), 0, 0, w, h, GL_COLOR_BUFFER_BIT,
                      sourceSize == target.size ? GL_NEAREST : GL_LINEAR);
    glDeleteFramebuffers(1, &reader);
    return true;
}

void GpuPassRunner::setSecondOutput(const QString &uid, const std::array<float, 4> *clear)
{
    if (!frame || !frame->targets.contains(frame->current))
        return;
    glBindFramebuffer(GL_FRAMEBUFFER, frame->targets[frame->current].framebuffer);
    if (uid.isEmpty() || uid == frame->current || !frame->targets.contains(uid)) {
        if (!frame->second.isEmpty()) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, 0, 0);
            const GLenum one[] = {GL_COLOR_ATTACHMENT0};
            glDrawBuffers(1, one);
        }
        frame->second.clear();
        twoOutputs = false;
        return;
    }
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, frame->targets[uid].texture, 0);
    const GLenum both[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    glDrawBuffers(2, both);
    if (clear) {
        glColorMask(true, true, true, true);
        glClearBufferfv(GL_COLOR, 1, clear->data());
    }
    // Only a pass whose shader writes the second output draws into it (see draw): what a
    // shader leaves unwritten is undefined, and would spoil what is there.
    const GLenum firstOnly[] = {GL_COLOR_ATTACHMENT0, GL_NONE};
    glDrawBuffers(2, firstOnly);
    frame->second = uid;
    twoOutputs = true;
}

bool GpuPassRunner::drawPostEffect(const QList<GpuPass> &passes, double time, QString &error)
{
    return draw(passes, nullptr, time, error);
}

bool GpuPassRunner::drawMesh(const QList<GpuPass> &passes, const GpuMesh &mesh, double time, QString &error)
{
    const qsizetype vertices = mesh.positions.size() / 2;
    if (vertices < 3 || mesh.texture0.size() != vertices * 2 || mesh.texture1.size() != vertices * 2 ||
        mesh.indices.isEmpty() || mesh.indices.size() % 3 != 0 ||
        std::any_of(mesh.indices.cbegin(), mesh.indices.cend(), [&](quint16 index) { return index >= vertices; })) {
        error = QStringLiteral("Mesh has inconsistent vertex or index data.");
        return false;
    }
    return draw(passes, &mesh, time, error);
}

bool GpuPassRunner::drawMesh3D(const QList<GpuPass> &passes, const GpuMesh3D &mesh, const GpuScene3D &scene, double time,
                               QString &error)
{
    if (mesh.vertices.isEmpty() || mesh.vertices.size() % 15 || mesh.indices.isEmpty() || mesh.indices.size() % 3) {
        error = QStringLiteral("The mesh has no triangles.");
        return false;
    }
    // What the engine tells the shader about the scene before compiling it.
    QList<GpuPass> prepared = passes;
    for (GpuPass &pass : prepared) {
        const auto define = [&](const char *name, const std::string &value) {
            for (auto &entry : pass.defines)
                if (entry.first == name)
                    return;
            pass.defines.push_back({name, value});
        };
        // Counts of zero are left to the headers' own defaults: they size arrays with them.
        if (!scene.directional.isEmpty())
            define("sc_DirectionalLightsCount", std::to_string(scene.directional.size()));
        if (!scene.points.isEmpty())
            define("sc_PointLightsCount", std::to_string(scene.points.size()));
        if (scene.hasEnvironment || !scene.ambient.isEmpty()) {
            // The headers default every mode name to 0; the engine numbers them apart.
            define("sc_AmbientLightMode_Constant", "0");
            define("sc_AmbientLightMode_EnvironmentMap", "1");
            define("sc_AmbientLightMode_FromCamera", "2");
            define("sc_AmbientLightMode_SphericalHarmonics", "3");
        }
        // Constant ambient lights: each one's mode is left at the headers' 0, which is "constant".
        if (!scene.ambient.isEmpty())
            define("sc_AmbientLightsCount", std::to_string(std::min<qsizetype>(3, scene.ambient.size())));
        if (scene.hasEnvironment) {
            define("sc_EnvLightMode", "1");
            define("sc_HasDiffuseEnvmap", "1");
            define("sc_MaxTextureImageUnits", "16");
            pass.textures.append(scene.envDiffuse);
            pass.textures.last().name = "sc_EnvmapDiffuse";
            pass.textures.append(scene.envSpecular);
            pass.textures.last().name = "sc_EnvmapSpecular";
        }
    }
    return draw(prepared, nullptr, time, error, &mesh, &scene);
}

bool GpuPassRunner::warpGrid(const QList<float> &vertices, int columns, int rows, QString &error)
{
    if (!frame || !frame->targets.contains(frame->current)) {
        error = QStringLiteral("No render target selected.");
        return false;
    }
    if (columns < 2 || rows < 2 || vertices.size() != qsizetype(columns) * rows * 4) {
        error = QStringLiteral("The warp grid does not match its size.");
        return false;
    }
    if (!warpProgram) {
        static const char vertex[] = "#version 300 es\nlayout(location=0) in vec4 grid;\nout vec2 uv;\n"
                                     "void main(){uv=grid.xy*0.5+0.5+grid.zw*0.5;gl_Position=vec4(grid.xy,0.0,1.0);}\n";
        static const char fragment[] = "#version 300 es\nprecision highp float;\nuniform sampler2D before;\nin vec2 uv;\nout vec4 color;\n"
                                       "void main(){color=texture(before,uv);}\n";
        const GLuint vs = compileStage(GL_VERTEX_SHADER, vertex, error);
        const GLuint fs = vs ? compileStage(GL_FRAGMENT_SHADER, fragment, error) : 0;
        if (!vs || !fs)
            return false;
        warpProgram = glCreateProgram();
        glAttachShader(warpProgram, vs);
        glAttachShader(warpProgram, fs);
        glLinkProgram(warpProgram);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linked = 0;
        glGetProgramiv(warpProgram, GL_LINK_STATUS, &linked);
        if (!linked) {
            glDeleteProgram(warpProgram);
            warpProgram = 0;
            error = QStringLiteral("Could not link the warp program.");
            return false;
        }
        glGenVertexArrays(1, &warpArray);
        glBindVertexArray(warpArray);
        glGenBuffers(1, &warpBuffer);
        glBindBuffer(GL_ARRAY_BUFFER, warpBuffer);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
        glGenBuffers(1, &warpIndices);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, warpIndices);
    }
    // Two triangles per cell, split from the bottom left to the top right as the engine's grid is.
    QList<quint16> indices;
    indices.reserve((columns - 1) * (rows - 1) * 6);
    for (int y = 0; y + 1 < rows; ++y)
        for (int x = 0; x + 1 < columns; ++x) {
            const quint16 top = quint16(y * columns + x), bottom = quint16(top + columns);
            indices << top << bottom << quint16(top + 1) << quint16(top + 1) << bottom << quint16(bottom + 1);
        }
    const Target &target = frame->targets[frame->current];
    const Target &copy = frame->copyFor(target.size);
    const int w = target.size.width(), h = target.size.height();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, target.framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, copy.framebuffer);
    glColorMask(true, true, true, true);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
    glViewport(0, 0, w, h);
    glDisable(GL_BLEND);
    glUseProgram(warpProgram);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, copy.texture);
    glUniform1i(glGetUniformLocation(warpProgram, "before"), 0);
    glBindVertexArray(warpArray);
    glBindBuffer(GL_ARRAY_BUFFER, warpBuffer);
    glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(float), vertices.constData(), GL_STREAM_DRAW);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(quint16), indices.constData(), GL_STREAM_DRAW);
    glDrawElements(GL_TRIANGLES, indices.size(), GL_UNSIGNED_SHORT, nullptr);
    glBindVertexArray(quad);
    return true;
}

bool GpuPassRunner::liquify(const QList<std::array<float, 4>> &points, QString &error)
{
    if (!frame || !frame->targets.contains(frame->current)) {
        error = QStringLiteral("No render target selected.");
        return false;
    }
    if (points.isEmpty() || points.size() > 8) {
        error = QStringLiteral("Liquify takes one to eight points.");
        return false;
    }
    if (!liquifyProgram) {
        static const char vertex[] = "#version 300 es\nlayout(location=0) in vec4 position;\n"
                                     "void main(){gl_Position=vec4(position.xy,0.0,1.0);}\n";
        static const char fragment[] =
            "#version 300 es\nprecision highp float;\nuniform sampler2D before;\nuniform vec4 points[8];\nuniform int count;\n"
            "uniform vec2 size;\nout vec4 color;\n"
            "void main(){vec2 p=vec2(gl_FragCoord.x,size.y-gl_FragCoord.y);vec2 shift=vec2(0.0);"
            "for(int i=0;i<8;++i){if(i>=count)break;vec2 d=p-points[i].xy;float ratio=dot(d,d)/points[i].z;"
            "if(ratio<1.0)shift+=d*(pow(max(ratio,1.0/1280.0),points[i].w)-1.0);}"
            "vec2 s=p+shift;color=texture(before,vec2(s.x/size.x,1.0-s.y/size.y));}\n";
        const GLuint vs = compileStage(GL_VERTEX_SHADER, vertex, error);
        const GLuint fs = vs ? compileStage(GL_FRAGMENT_SHADER, fragment, error) : 0;
        if (!vs || !fs)
            return false;
        liquifyProgram = glCreateProgram();
        glAttachShader(liquifyProgram, vs);
        glAttachShader(liquifyProgram, fs);
        glLinkProgram(liquifyProgram);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linked = 0;
        glGetProgramiv(liquifyProgram, GL_LINK_STATUS, &linked);
        if (!linked) {
            glDeleteProgram(liquifyProgram);
            liquifyProgram = 0;
            error = QStringLiteral("Could not link the liquify program.");
            return false;
        }
    }
    const Target &target = frame->targets[frame->current];
    const Target &copy = frame->copyFor(target.size);
    const int w = target.size.width(), h = target.size.height();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, target.framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, copy.framebuffer);
    glColorMask(true, true, true, true);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
    glViewport(0, 0, w, h);
    glDisable(GL_BLEND);
    glUseProgram(liquifyProgram);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, copy.texture);
    glUniform1i(glGetUniformLocation(liquifyProgram, "before"), 0);
    glUniform1i(glGetUniformLocation(liquifyProgram, "count"), int(points.size()));
    glUniform2f(glGetUniformLocation(liquifyProgram, "size"), float(w), float(h));
    float values[32] = {};
    for (qsizetype i = 0; i < points.size(); ++i)
        for (int k = 0; k < 4; ++k)
            values[i * 4 + k] = points[i][k];
    glUniform4fv(glGetUniformLocation(liquifyProgram, "points"), 8, values);
    glBindVertexArray(quad);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    return true;
}

bool GpuPassRunner::drawInset(const QList<float> &vertices, const QList<quint16> &indices, QString &error)
{
    if (!frame || !frame->targets.contains(frame->current)) {
        error = QStringLiteral("No render target selected.");
        return false;
    }
    if (vertices.isEmpty() || vertices.size() % 5 != 0 || indices.isEmpty() || indices.size() % 3 != 0) {
        error = QStringLiteral("The inset has no mesh.");
        return false;
    }
    if (!insetProgram) {
        static const char vertex[] = "#version 300 es\nlayout(location=0) in vec2 position;\nlayout(location=1) in vec2 from;\n"
                                     "layout(location=2) in float gone;\nout vec2 uv;\nout float fade;\n"
                                     "void main(){uv=from;fade=gone;gl_Position=vec4(position,0.0,1.0);}\n";
        // The camera picture is stored bottom row first.
        static const char fragment[] = "#version 300 es\nprecision highp float;\nuniform sampler2D picture;\nin vec2 uv;\nin float fade;\n"
                                       "out vec4 color;\n"
                                       "void main(){color=vec4(texture(picture,vec2(uv.x,1.0-uv.y)).rgb,1.0-clamp(fade,0.0,1.0));}\n";
        const GLuint vs = compileStage(GL_VERTEX_SHADER, vertex, error);
        const GLuint fs = vs ? compileStage(GL_FRAGMENT_SHADER, fragment, error) : 0;
        if (!vs || !fs)
            return false;
        insetProgram = glCreateProgram();
        glAttachShader(insetProgram, vs);
        glAttachShader(insetProgram, fs);
        glLinkProgram(insetProgram);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linked = 0;
        glGetProgramiv(insetProgram, GL_LINK_STATUS, &linked);
        if (!linked) {
            glDeleteProgram(insetProgram);
            insetProgram = 0;
            error = QStringLiteral("Could not link the inset program.");
            return false;
        }
        glGenVertexArrays(1, &insetArray);
        glGenBuffers(1, &insetBuffer);
        glGenBuffers(1, &insetIndexBuffer);
    }
    const Target &target = frame->targets[frame->current];
    glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
    glViewport(0, 0, target.size.width(), target.size.height());
    glColorMask(true, true, true, true);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(insetProgram);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, frame->camera);
    glUniform1i(glGetUniformLocation(insetProgram, "picture"), 0);
    glBindVertexArray(insetArray);
    glBindBuffer(GL_ARRAY_BUFFER, insetBuffer);
    glBufferData(GL_ARRAY_BUFFER, vertices.size() * qsizetype(sizeof(float)), vertices.constData(), GL_STREAM_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, insetIndexBuffer);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * qsizetype(sizeof(quint16)), indices.constData(), GL_STREAM_DRAW);
    const GLsizei stride = 5 * sizeof(float);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(2 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(4 * sizeof(float)));
    glDrawElements(GL_TRIANGLES, GLsizei(indices.size()), GL_UNSIGNED_SHORT, nullptr);
    glBindVertexArray(quad);
    glDisable(GL_BLEND);
    return true;
}

void GpuPassRunner::clearDepth()
{
    if (!frame || !frame->targets.contains(frame->current) || !frame->targets[frame->current].depth)
        return;
    glBindFramebuffer(GL_FRAMEBUFFER, frame->targets[frame->current].framebuffer);
    glDepthMask(GL_TRUE);
    glClearDepthf(1);
    glClear(GL_DEPTH_BUFFER_BIT);
    glDepthMask(GL_FALSE);
}

bool GpuPassRunner::draw(const QList<GpuPass> &passes, const GpuMesh *mesh, double time, QString &error, const GpuMesh3D *mesh3d,
                         const GpuScene3D *scene)
{
    if (!frame || !frame->targets.contains(frame->current)) {
        error = QStringLiteral("No render target selected.");
        return false;
    }
    // Build every program first, so an effect is drawn completely or not at all.
    QList<Program *> entries;
    for (const auto &pass : passes) {
        for (const auto &texture : pass.textures) {
            if (!texture.segmentation.isEmpty() && segmentationMasks.value(texture.segmentation).isNull()) {
                error = QStringLiteral("%1: Texture %2 needs a %3 segmentation mask, and none is made.")
                            .arg(pass.label, texture.name, texture.segmentation);
                return false;
            }
        }
        Program *entry = program(pass, error, scene ? scene->space : 3);
        if (entry && !blendRule(pass.blendMode)) {
            error = QStringLiteral("Unsupported blend mode %1.").arg(pass.blendMode);
            entry = nullptr;
        }
        if (!entry) {
            error = QStringLiteral("%1: %2").arg(pass.label, error);
            return false;
        }
        entries.append(entry);
    }
    if (scene)
        frame->targets[frame->current].ensureDepth(frame->targets[frame->current].size);
    const Target &current = frame->targets[frame->current];
    const Target &screen = frame->copyFor(current.size);
    const QSize size = current.size;
    const float w = size.width(), h = size.height();
    const GLuint camera = frame->camera;
    // Scene values the engine supplies to 3D draws, by uniform name.
    QHash<QString, QList<float>> engine;
    if (scene) {
        const auto put4 = [&](const QString &name, const QMatrix4x4 &matrix) {
            const QList<float> forward(matrix.constData(), matrix.constData() + 16);
            const QMatrix4x4 inverse = matrix.inverted();
            const QList<float> backward(inverse.constData(), inverse.constData() + 16);
            for (const QString &suffix : {QString(), QStringLiteral("Array")}) {
                engine.insert(name + suffix, forward);
                engine.insert(name + "Inverse" + suffix, backward);
            }
        };
        const auto put3 = [&](const QString &name, const QMatrix4x4 &matrix) {
            const QMatrix3x3 normal = matrix.normalMatrix(), plain = matrix.toGenericMatrix<3, 3>();
            for (const QString &suffix : {QString(), QStringLiteral("Array")}) {
                engine.insert(name + suffix, QList<float>(normal.constData(), normal.constData() + 9));
                engine.insert(name + "Inverse" + suffix, QList<float>(plain.constData(), plain.constData() + 9));
            }
        };
        put4("sc_ModelMatrix", scene->model);
        put4("sc_ViewMatrix", scene->view);
        put4("sc_ProjectionMatrix", scene->projection);
        put4("sc_ViewProjectionMatrix", scene->projection * scene->view);
        put4("sc_ModelViewMatrix", scene->view * scene->model);
        put4("sc_ModelViewProjectionMatrix", scene->projection * scene->view * scene->model);
        put3("sc_NormalMatrix", scene->model);
        put3("sc_ViewNormalMatrix", scene->view);
        engine.insert("sc_Camera.position", {scene->cameraPosition.x(), scene->cameraPosition.y(), scene->cameraPosition.z()});
        engine.insert("sc_Camera.aspect", {w / h});
        engine.insert("sc_Camera.clipPlanes", {scene->nearPlane, scene->farPlane});
        for (qsizetype i = 0; i < scene->directional.size(); ++i) {
            const auto &light = scene->directional[i];
            engine.insert(QStringLiteral("sc_DirectionalLights[%1].direction").arg(i),
                          {light.direction.x(), light.direction.y(), light.direction.z()});
            engine.insert(QStringLiteral("sc_DirectionalLights[%1].color").arg(i), {light.color.x(), light.color.y(), light.color.z(), 1});
        }
        for (qsizetype i = 0; i < scene->points.size(); ++i) {
            const auto &light = scene->points[i];
            engine.insert(QStringLiteral("sc_PointLights[%1].position").arg(i), {light.position.x(), light.position.y(), light.position.z()});
            engine.insert(QStringLiteral("sc_PointLights[%1].color").arg(i), {light.color.x(), light.color.y(), light.color.z(), 1});
        }
        for (qsizetype i = 0; i < scene->ambient.size() && i < 3; ++i) {
            engine.insert(QStringLiteral("sc_AmbientLights[%1].color").arg(i), {scene->ambient[i].x(), scene->ambient[i].y(), scene->ambient[i].z()});
            engine.insert(QStringLiteral("sc_AmbientLights[%1].intensity").arg(i), {1});
        }
        engine.insert("sc_EnvmapExposure", {scene->envExposure});
        engine.insert("sc_EnvmapRotation", {0, scene->envRotation, 0}); // shaders read the turn about the vertical from .y
        engine.insert("sc_ShIntensity", {0});
    }
    GLuint colorBuffer = 0; // the mesh's vertex colours, for this draw
    bool hairSlots = false; // slots 6 to 8 point at this mesh
    if (mesh3d) {
        glBindVertexArray(meshArray);
        glBindBuffer(GL_ARRAY_BUFFER, meshBuffer);
        glBufferData(GL_ARRAY_BUFFER, mesh3d->vertices.size() * sizeof(float), mesh3d->vertices.constData(), GL_STREAM_DRAW);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, mesh3d->indices.size() * sizeof(quint16), mesh3d->indices.constData(),
                     GL_STREAM_DRAW);
        if (mesh3d->colors.size() == mesh3d->vertices.size() / 15 * 4) {
            GLuint buffer = 0;
            glGenBuffers(1, &buffer);
            glBindBuffer(GL_ARRAY_BUFFER, buffer);
            glBufferData(GL_ARRAY_BUFFER, mesh3d->colors.size() * sizeof(float), mesh3d->colors.constData(), GL_STREAM_DRAW);
            glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, 0, nullptr);
            // The same numbers for a hair shader, with the next and previous points from the normal and tangent.
            glVertexAttribPointer(8, 4, GL_FLOAT, GL_FALSE, 0, nullptr);
            glBindBuffer(GL_ARRAY_BUFFER, meshBuffer);
            glVertexAttribPointer(6, 3, GL_FLOAT, GL_FALSE, 15 * sizeof(float), reinterpret_cast<const void *>(4 * sizeof(float)));
            glVertexAttribPointer(7, 3, GL_FLOAT, GL_FALSE, 15 * sizeof(float), reinterpret_cast<const void *>(7 * sizeof(float)));
            colorBuffer = buffer;
            hairSlots = true;
        }
    } else if (mesh) {
        // Same layout as the quad: position, normal, tangent, texture0, texture1.
        const qsizetype vertices = mesh->positions.size() / 2;
        QList<float> data;
        data.reserve(vertices * 15);
        for (qsizetype i = 0; i < vertices; ++i)
            data << mesh->positions[i * 2] << mesh->positions[i * 2 + 1] << 0 << 1 << 0 << 0 << 1 << 1 << 0 << 0 << 1
                 << mesh->texture0[i * 2] << mesh->texture0[i * 2 + 1] << mesh->texture1[i * 2] << mesh->texture1[i * 2 + 1];
        glBindVertexArray(meshArray);
        glBindBuffer(GL_ARRAY_BUFFER, meshBuffer);
        glBufferData(GL_ARRAY_BUFFER, data.size() * sizeof(float), data.constData(), GL_STREAM_DRAW);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, mesh->indices.size() * sizeof(quint16), mesh->indices.constData(),
                     GL_STREAM_DRAW);
        // Vertex colours, when the mesh has them, in a buffer of their own at the "color" attribute (5).
        if (mesh->colors.size() == vertices * 4) {
            GLuint buffer = 0;
            glGenBuffers(1, &buffer);
            glBindBuffer(GL_ARRAY_BUFFER, buffer);
            glBufferData(GL_ARRAY_BUFFER, mesh->colors.size() * sizeof(float), mesh->colors.constData(), GL_STREAM_DRAW);
            glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, 0, nullptr);
            glBindBuffer(GL_ARRAY_BUFFER, meshBuffer);
            colorBuffer = buffer;
        }
    } else {
        glBindVertexArray(quad);
    }

    for (int index = 0; index < passes.size(); ++index) {
        const auto &pass = passes[index];
        Program *entry = entries[index];
        applyBlendState(pass.blendMode);
        // A full-screen effect that reads the screen through a texture of its own
        // and is set to screen-blend or to add has already combined itself with the
        // picture (Lens Studio's Bloom does: 1 - (1 - screen)(1 - bloom); its Analog TV
        // writes the screen, shifted, plus its dust). Blending it onto the picture
        // again would brighten everything twice; the original does not. Inferred from
        // two Lenses (58235580878 for screen, 58298990883 for add). It may be that the
        // client draws such an effect onto an empty target, which gives the same for
        // these two modes; no Lens here tells the two apart.
        // The same holds for premultiplied alpha as the newer graph post effects set it
        // (mode 13): their colour lookup writes an alpha of zero, which blended would add
        // the graded picture onto the plain one. The original shows the graded picture
        // alone, to the unit (Lens 60061180893).
        // And for multiply (mode 10): a Shake effect that writes the screen, shifted, would
        // otherwise square the picture (Lens 59919690880: far too dark, and far too bright
        // under the negative drawn after it).
        if (!mesh && !mesh3d && (pass.blendMode == 3 || pass.blendMode == 7 || pass.blendMode == 10 || pass.blendMode == 13) &&
            (std::any_of(pass.textures.cbegin(), pass.textures.cend(),
                         [](const GpuTexture &texture) { return texture.source == GpuTexture::Source::Screen; }) ||
             // The older shaders read the screen under the engine's own name, with no texture
             // of theirs (Pixelization in Lens 36648560875, set to screen-blend).
             std::any_of(entry->uniforms.cbegin(), entry->uniforms.cend(),
                         [](const Program::Uniform &uniform) { return uniform.name == "sc_ScreenTexture"; })))
            glDisable(GL_BLEND);
        // The screen texture is a copy of the target so far, so the pass can read what it overwrites.
        glBindFramebuffer(GL_READ_FRAMEBUFFER, current.framebuffer);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, screen.framebuffer);
        glColorMask(true, true, true, true);
        glBlitFramebuffer(0, 0, size.width(), size.height(), 0, 0, size.width(), size.height(), GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, current.framebuffer);
        glViewport(0, 0, size.width(), size.height());
        glColorMask(pass.colorMask[0], pass.colorMask[1], pass.colorMask[2], pass.colorMask[3]);
        if (scene) {
            static const GLenum functions[] = {GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
            if (pass.depthTest) {
                glEnable(GL_DEPTH_TEST);
                glDepthFunc(functions[std::clamp(pass.depthFunc, 0, 7)]);
            } else {
                glDisable(GL_DEPTH_TEST);
            }
            // Without the depth test nothing is written, so a pass that only writes still needs it on.
            if (pass.depthWrite && !pass.depthTest) {
                glEnable(GL_DEPTH_TEST);
                glDepthFunc(GL_ALWAYS);
            }
            glDepthMask(pass.depthWrite);
            if (pass.twoSided) {
                glDisable(GL_CULL_FACE);
            } else {
                glEnable(GL_CULL_FACE);
                glCullFace(pass.cullMode == 0 ? GL_FRONT : GL_BACK);
            }
        }
        glUseProgram(entry->id);
        if (twoOutputs) {
            const GLenum buffers[] = {GL_COLOR_ATTACHMENT0, entry->writesSecond ? GLenum(GL_COLOR_ATTACHMENT1) : GLenum(GL_NONE)};
            glDrawBuffers(2, buffers);
        }
        for (GLuint slot = 6; slot <= 8; ++slot) {
            if (hairSlots && entry->hairAttributes)
                glEnableVertexAttribArray(slot);
            else
                glDisableVertexAttribArray(slot);
        }
        if (entry->colorAttribute >= 0) {
            if (colorBuffer && entry->colorAttribute == 5) {
                glEnableVertexAttribArray(5);
            } else {
                glDisableVertexAttribArray(entry->colorAttribute);
                glVertexAttrib4f(entry->colorAttribute, 1, 1, 1, 1);
            }
        }

        int unit = 0;
        static const float identity3[] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        static const float identity4[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        for (const auto &uniform : std::as_const(entry->uniforms)) {
            if (uniform.location < 0)
                continue;
            const QString &name = uniform.name;
            if (isSampler(uniform.type)) {
                // Select the unit first: creating a texture binds it to the active unit.
                glActiveTexture(GL_TEXTURE0 + unit);
                GLuint texture = 0;
                if (name == "sc_ScreenTexture") {
                    texture = screen.texture;
                } else {
                    for (const auto &candidate : pass.textures) {
                        if (candidate.name != name)
                            continue;
                        if (candidate.source == GpuTexture::Source::Camera) {
                            texture = camera;
                        } else if (candidate.source == GpuTexture::Source::Screen) {
                            texture = screen.texture;
                        } else if (candidate.source == GpuTexture::Source::Target) {
                            // A pass cannot sample the target it draws into, so that case reads the copy.
                            if (candidate.target == frame->current || frame->single)
                                texture = screen.texture;
                            else if (frame->targets.contains(candidate.target)) {
                                texture = frame->targets[candidate.target].texture;
                                // Blurs read another camera's target at coarse mip levels
                                // (Bloom: textureLod at blurSize + 0.7), so it needs them.
                                glBindTexture(GL_TEXTURE_2D, texture);
                                glGenerateMipmap(GL_TEXTURE_2D);
                                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
                            }
                        } else {
                            // QImage::cacheKey identifies shared pixel data. Compressed data is
                            // hashed, since a pointer could be reused by other content.
                            QImage picture = candidate.segmentation.isEmpty() ? candidate.image
                                                                              : segmentationMasks.value(candidate.segmentation);
                            if (!candidate.segmentation.isEmpty() && candidate.segmentationFeather > 0)
                                picture = featherMask(picture, candidate.segmentationFeather);
                            quint64 key = candidate.compressedLevels.isEmpty()
                                              ? quint64(picture.cacheKey())
                                              : quint64(qHash(candidate.compressedLevels.first(), size_t(0x9e3779b9))) ^
                                                    (quint64(candidate.compressedLevels.first().size()) << 32);
                            // Added to the frame (add, add with alpha, screen): see withBlackGround.
                            const bool level = levelGlowPictures && candidate.segmentation.isEmpty() && candidate.compressedLevels.isEmpty() &&
                                               (pass.blendMode == 2 || pass.blendMode == 3 || pass.blendMode == 7);
                            key = key * 31 + quint64(candidate.filter + 4 * candidate.wrapU + 16 * candidate.wrapV +
                                                     64 * int(candidate.mipmaps) + 128 * int(!candidate.compressedLevels.isEmpty()) +
                                                     256 * int(level) + 512 * int(candidate.segmentationFeather * 100));
                            auto &cached = textureCache[key];
                            if (!cached.texture)
                                cached.texture = candidate.compressedLevels.isEmpty()
                                                     ? uploadTexture(level ? withBlackGround(picture) : picture, candidate.filter,
                                                                     candidate.wrapU, candidate.wrapV, candidate.mipmaps,
                                                                     level ? QList<QImage>() : candidate.levels)
                                                     : uploadCompressed(candidate);
                            cached.lastUsed = frameNumber;
                            texture = cached.texture;
                        }
                    }
                }
                if (!texture || uniform.type != GL_SAMPLER_2D) {
                    unset.append(pass.label + ": " + name);
                    continue;
                }
                glBindTexture(GL_TEXTURE_2D, texture);
                glUniform1i(uniform.location, unit++);
                continue;
            }
            const GpuUniform *value = nullptr;
            for (const auto &candidate : pass.uniforms)
                if (candidate.name == name)
                    value = &candidate;
            // "<texture>Size" and "<texture>Dims" are the texture's width, height and
            // their inverses. Materials store a placeholder (1, 1, 1, 1) for them and
            // the engine fills in the real size; blurs step by it.
            const GpuTexture *sized = nullptr;
            if (uniform.type == GL_FLOAT_VEC4 && (name.endsWith("Size") || name.endsWith("Dims"))) {
                const QString base = name.chopped(4);
                for (const auto &candidate : pass.textures)
                    if (candidate.name == base)
                        sized = &candidate;
            }
            if (sized) {
                QSize real = sized->source == GpuTexture::Source::Image
                                 ? (sized->compressedLevels.isEmpty() ? sized->image.size() : sized->compressedSize)
                                 : size;
                // Another render target has its own size; the camera picture, the frame's.
                if (sized->source == GpuTexture::Source::Target && sized->target != frame->current && frame->targets.contains(sized->target))
                    real = frame->targets[sized->target].size;
                else if (sized->source == GpuTexture::Source::Camera)
                    real = frame->size;
                if (real.isEmpty())
                    real = size;
                glUniform4f(uniform.location, real.width(), real.height(), 1.0f / real.width(), 1.0f / real.height());
            } else if (value) {
                setFloats(uniform.location, uniform.type, value->values);
            } else if (engine.contains(name)) {
                setFloats(uniform.location, uniform.type, engine.value(name));
            } else if (name.endsWith("Size") && uniform.type == GL_FLOAT_VEC4 && scene && name.startsWith("sc_Envmap")) {
                // Width, height and their inverses of an environment map.
                const QSize map = (name.contains("Diffuse") ? scene->envDiffuse : scene->envSpecular).image.size();
                const QSize real = map.isEmpty() ? (name.contains("Diffuse") ? scene->envDiffuse : scene->envSpecular).compressedSize : map;
                glUniform4f(uniform.location, real.width(), real.height(), real.isEmpty() ? 0 : 1.0f / real.width(),
                            real.isEmpty() ? 0 : 1.0f / real.height());
            } else if (name == "sc_ScreenTextureSize" && uniform.type == GL_FLOAT_VEC4) {
                // The screen texture is the size of what is being drawn into; blurs step by it.
                glUniform4f(uniform.location, w, h, 1 / w, 1 / h);
            } else if (name == "sc_WindowToViewportTransform") {
                glUniform4f(uniform.location, 1 / w, 1 / h, 0, 0);
            } else if (name == "sc_Time") {
                glUniform4f(uniform.location, float(time), 1.0f / 30, 0, 0);
            } else if (name == "sc_Camera.aspect") {
                glUniform1f(uniform.location, w / h);
            } else if (name == "sc_Camera.position") {
                glUniform3f(uniform.location, 0, 0, 0);
            } else if (name == "sc_Camera.clipPlanes") {
                glUniform2f(uniform.location, 1, 1000);
            } else if (name.endsWith("UvMinMax") && uniform.type == GL_FLOAT_VEC4) {
                glUniform4f(uniform.location, 0, 0, 1, 1);
            } else if (uniform.type == GL_FLOAT_MAT3) {
                glUniformMatrix3fv(uniform.location, 1, GL_FALSE, identity3);
            } else if (uniform.type == GL_FLOAT_MAT4) {
                glUniformMatrix4fv(uniform.location, 1, GL_FALSE, identity4);
            } else {
                unset.append(pass.label + ": " + name);
            }
        }
        if (mesh3d)
            glDrawElements(GL_TRIANGLES, mesh3d->indices.size(), GL_UNSIGNED_SHORT, nullptr);
        else if (mesh)
            glDrawElements(GL_TRIANGLES, mesh->indices.size(), GL_UNSIGNED_SHORT, nullptr);
        else
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    if (scene) {
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDepthMask(GL_FALSE);
    }
    if (colorBuffer) {
        glDisableVertexAttribArray(5);
        glDeleteBuffers(1, &colorBuffer);
    }
    if (twoOutputs) {
        const GLenum firstOnly[] = {GL_COLOR_ATTACHMENT0, GL_NONE};
        glDrawBuffers(2, firstOnly);
    }
    glBindVertexArray(quad);
    glColorMask(true, true, true, true);
    glDisable(GL_BLEND);
    return true;
}

bool GpuPassRunner::beginMask(QString &error)
{
    if (!frame || !frame->targets.contains(frame->current)) {
        error = QStringLiteral("No render target is selected for a masked camera.");
        return false;
    }
    if (!frame->beforeMask.framebuffer)
        frame->beforeMask.create(frame->size);
    if (frame->targets[frame->current].size != frame->size) {
        error = QStringLiteral("A masked camera draws into a render target of its own size, which is not supported.");
        return false;
    }
    const int w = frame->size.width(), h = frame->size.height();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, frame->targets[frame->current].framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, frame->beforeMask.framebuffer);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    frame->masking = true;
    return true;
}

bool GpuPassRunner::endMask(const QImage &mask, bool invert, QString &error)
{
    if (!frame || !frame->masking || !frame->targets.contains(frame->current) || mask.isNull()) {
        error = QStringLiteral("No masked camera is open, or the mask is empty.");
        return false;
    }
    frame->masking = false;
    if (!maskProgram) {
        static const char vertex[] = "#version 300 es\nlayout(location=0) in vec4 position;\nout vec2 uv;\n"
                                     "void main(){uv=position.xy*0.5+0.5;gl_Position=vec4(position.xy,0.0,1.0);}\n";
        static const char fragment[] =
            "#version 300 es\nprecision highp float;\nuniform sampler2D before;\nuniform sampler2D after;\n"
            "uniform sampler2D mask;\nuniform float invert;\nin vec2 uv;\nout vec4 color;\n"
            "void main(){float m=texture(mask,uv).r;m=mix(m,1.0-m,invert);"
            "color=mix(texture(before,uv),texture(after,uv),m);}\n";
        const GLuint vs = compileStage(GL_VERTEX_SHADER, vertex, error);
        const GLuint fs = vs ? compileStage(GL_FRAGMENT_SHADER, fragment, error) : 0;
        if (!vs || !fs)
            return false;
        maskProgram = glCreateProgram();
        glAttachShader(maskProgram, vs);
        glAttachShader(maskProgram, fs);
        glLinkProgram(maskProgram);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint linked = 0;
        glGetProgramiv(maskProgram, GL_LINK_STATUS, &linked);
        if (!linked) {
            glDeleteProgram(maskProgram);
            maskProgram = 0;
            error = QStringLiteral("Could not link the camera mask program.");
            return false;
        }
    }
    const Target &target = frame->targets[frame->current];
    const int w = frame->size.width(), h = frame->size.height();
    // The target cannot be read while it is drawn, so its masked content goes through the screen copy.
    glBindFramebuffer(GL_READ_FRAMEBUFFER, target.framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, frame->screen.framebuffer);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    const GLuint maskTexture = uploadTexture(mask, 1, 0, 0, false);
    glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
    glViewport(0, 0, w, h);
    glDisable(GL_BLEND);
    glColorMask(true, true, true, true);
    glUseProgram(maskProgram);
    const GLuint textures[] = {frame->beforeMask.texture, frame->screen.texture, maskTexture};
    const char *const names[] = {"before", "after", "mask"};
    for (int i = 0; i < 3; ++i) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glUniform1i(glGetUniformLocation(maskProgram, names[i]), i);
    }
    glUniform1f(glGetUniformLocation(maskProgram, "invert"), invert ? 1.0f : 0.0f);
    glBindVertexArray(quad);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glActiveTexture(GL_TEXTURE0);
    glDeleteTextures(1, &maskTexture);
    return true;
}

QImage GpuPassRunner::endFrame(const QString &output, QString &error, bool keepTargets)
{
    if (!frame || !frame->targets.contains(output)) {
        error = QStringLiteral("Unknown output render target %1.").arg(output);
        discardFrame();
        return {};
    }
    const QSize size = frame->size;
    QImage result(size, QImage::Format_RGBA8888);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, frame->targets[output].framebuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glPixelStorei(GL_PACK_ROW_LENGTH, result.bytesPerLine() / 4);
    glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_UNSIGNED_BYTE, result.bits());
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    const bool failed = glGetError() != GL_NO_ERROR;
    if (keepTargets && !failed) {
        glDeleteTextures(frame->temporary.size(), frame->temporary.constData());
        frame->temporary.clear();
        glDeleteTextures(1, &frame->camera);
        frame->camera = 0;
        frame->ended = true;
    } else {
        discardFrame();
    }
    if (failed) {
        error = QStringLiteral("OpenGL reported an error while drawing.");
        return {};
    }
    return result.flipped(Qt::Vertical);
}

QImage GpuPassRunner::runPostEffects(const QImage &image, const QList<GpuPass> &passes, double time, QString &error)
{
    const QString target = QStringLiteral("frame");
    LensTargetStart start;
    start.kind = LensTargetStart::Kind::Camera;
    const bool begun = beginFrame(image, {target}, error);
    if (begun)
        frame->single = true;
    if (!begun || !selectTarget(target, &start, error) || !drawPostEffect(passes, time, error)) {
        if (context.makeCurrent())
            discardFrame();
        return {};
    }
    return endFrame(target, error);
}

void setLevelGlowPictures(bool on)
{
    levelGlowPictures = on;
}
