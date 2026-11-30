#include "effectstage.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <GLES3/gl3.h>
#include <algorithm>
#include <cmath>

namespace {
const char *vertexSource = R"(#version 300 es
in vec2 corner;
void main() { gl_Position = vec4(corner, 0.0, 1.0); }
)";

const char *fragmentHead = R"(#version 300 es
precision highp float;
uniform sampler2D uImage, uPrevious, uMask;
uniform vec2 uResolution;
uniform float uTime, uAmount, uSeed;
uniform int uWhere;
out vec4 fragColor;
vec3 pic(vec2 uv) { return texture(uImage, clamp(uv, 0.0, 1.0)).rgb; }
vec3 prev(vec2 uv) { return texture(uPrevious, clamp(uv, 0.0, 1.0)).rgb; }
float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
float hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
float noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y);
}
// Turns a colour's hue by `turns` (1 is all the way round).
vec3 hueShift(vec3 c, float turns) {
    float a = turns * 6.2831853;
    vec3 k = vec3(0.57735);
    return c * cos(a) + cross(k, c) * sin(a) + k * dot(k, c) * (1.0 - cos(a));
}
#line 1
)";

const char *fragmentTail = R"(
void main() {
    vec2 uv = gl_FragCoord.xy / uResolution;
    vec3 plain = pic(uv);
    float weight = 1.0;
    if (uWhere != 0) {
        // The mask is small and hard-edged: five samples soften its border.
        vec2 step = 2.5 / uResolution;
        float person = (texture(uMask, uv).r * 2.0 + texture(uMask, uv + vec2(step.x, 0.0)).r + texture(uMask, uv - vec2(step.x, 0.0)).r +
                        texture(uMask, uv + vec2(0.0, step.y)).r + texture(uMask, uv - vec2(0.0, step.y)).r) / 6.0;
        person = smoothstep(0.3, 0.7, person);
        weight = uWhere == 1 ? person : 1.0 - person;
    }
    // Strength 0 is always the plain picture, whatever the effect does with uAmount.
    weight *= smoothstep(0.0, 0.06, uAmount);
    fragColor = vec4(mix(plain, clamp(effect(uv), 0.0, 1.0), weight), 1.0);
}
)";

unsigned compile(unsigned kind, const QByteArray &source, QString &error)
{
    const unsigned shader = glCreateShader(kind);
    const char *text = source.constData();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    int ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048] = {0};
        glGetShaderInfoLog(shader, sizeof log - 1, nullptr, log);
        error = QString::fromUtf8(log).trimmed();
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

void upload(unsigned texture, const QImage &image, bool gray)
{
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, gray ? image.bytesPerLine() : image.bytesPerLine() / 4);
    glTexImage2D(GL_TEXTURE_2D, 0, gray ? GL_R8 : GL_RGBA8, image.width(), image.height(), 0, gray ? GL_RED : GL_RGBA, GL_UNSIGNED_BYTE,
                 image.constBits());
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}
}

QString EffectStage::nameIn(const QString &source, const QString &fallback)
{
    static const QRegularExpression line(QStringLiteral("^\\s*//\\s*name:\\s*(\\S.{0,60}?)\\s*$"), QRegularExpression::MultilineOption);
    const auto match = line.match(source.left(600));
    return match.hasMatch() ? match.captured(1) : fallback;
}

QList<EffectInfo> EffectStage::list(const QString &builtinFolder, const QString &userFolder)
{
    QList<EffectInfo> found;
    for (const QString &folder : {builtinFolder, userFolder}) {
        if (folder.isEmpty())
            continue;
        const bool custom = folder == userFolder;
        for (const QFileInfo &entry : QDir(folder).entryInfoList({"*.glsl"}, QDir::Files, QDir::Name)) {
            QFile file(entry.filePath());
            if (!file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024)
                continue;
            const QString id = (custom ? QStringLiteral("my-") : QString()) + entry.completeBaseName();
            found.append({id, nameIn(QString::fromUtf8(file.read(600)), entry.completeBaseName()), entry.filePath(), custom});
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const EffectInfo &a, const EffectInfo &b) {
        return a.custom != b.custom ? !a.custom : a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return found;
}

void EffectStage::setLayers(const QList<Layer> &layers)
{
    std::lock_guard lock(mutex);
    wanted = layers.mid(0, mostLayers);
    for (Layer &layer : wanted) {
        layer.where = std::clamp(layer.where, 0, 2);
        layer.amount = std::clamp(layer.amount, 0.0f, 1.0f);
    }
    wanted.removeIf([](const Layer &layer) { return layer.source.isEmpty(); });
    trouble.clear();
}

void EffectStage::reseed()
{
    std::lock_guard lock(mutex);
    seed = std::fmod(seed * 1.618f + 7.31f, 97.0f);
}

void EffectStage::setSegmenter(const QString &programPath, const QStringList &arguments)
{
    std::lock_guard lock(mutex);
    segmentProgram = programPath;
    segmentArguments = arguments;
}

void EffectStage::setMask(const QImage &fixed)
{
    std::lock_guard lock(mutex);
    fixedMask = fixed.convertToFormat(QImage::Format_Grayscale8);
}

bool EffectStage::active() const
{
    std::lock_guard lock(mutex);
    return !wanted.isEmpty();
}

QString EffectStage::problem() const
{
    std::lock_guard lock(mutex);
    return trouble;
}

void EffectStage::setProblem(const QString &text)
{
    std::lock_guard lock(mutex);
    trouble = text;
}

unsigned EffectStage::build(const QString &source, QString &error)
{
    const unsigned vertex = compile(GL_VERTEX_SHADER, vertexSource, error);
    if (!vertex)
        return 0;
    const unsigned fragment = compile(GL_FRAGMENT_SHADER, QByteArray(fragmentHead) + source.toUtf8() + fragmentTail, error);
    if (!fragment) {
        glDeleteShader(vertex);
        return 0;
    }
    const unsigned linked = glCreateProgram();
    glAttachShader(linked, vertex);
    glAttachShader(linked, fragment);
    glBindAttribLocation(linked, 0, "corner");
    glLinkProgram(linked);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    int ok = 0;
    glGetProgramiv(linked, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048] = {0};
        glGetProgramInfoLog(linked, sizeof log - 1, nullptr, log);
        error = QString::fromUtf8(log).trimmed();
        glDeleteProgram(linked);
        return 0;
    }
    return linked;
}

QImage EffectStage::apply(const QImage &camera, const QImage &picture, double time)
{
    QList<Layer> layers;
    QString helper;
    QStringList helperArguments;
    QImage given;
    float seedNow;
    {
        std::lock_guard lock(mutex);
        layers = wanted;
        seedNow = seed;
        helper = segmentProgram;
        helperArguments = segmentArguments;
        given = fixedMask;
    }
    if (layers.isEmpty() || picture.isNull() || contextFailed)
        return picture;

    // The mask comes from the camera's picture.
    bool masked = std::any_of(layers.cbegin(), layers.cend(), [](const Layer &layer) { return layer.where != Everything; });
    QImage mask = given;
    if (masked && mask.isNull()) {
        if (!segmenter.started() && !maskMissing) {
            if (!helper.isEmpty() && QFile::exists(helper))
                segmenter.start(helper, helperArguments);
            else
                maskMissing = true;
        }
        if (segmenter.started())
            mask = segmenter.segment(camera.isNull() ? picture : camera, 12);
        if (maskMissing || !segmenter.problem().isEmpty()) {
            setProblem(QStringLiteral("Person and Background need the person mask: run tools/setup-segmentation. The effects are on everything meanwhile."));
            masked = false;
        } else if (mask.isNull()) {
            return picture; // the helper is still loading its model
        }
    }

    QString error;
    if (!contextReady) {
        if (!context.create(error)) {
            contextFailed = true;
            setProblem(QStringLiteral("Effects need the GPU: %1").arg(error));
            return picture;
        }
        contextReady = true;
    }
    if (!context.makeCurrent())
        return picture;
    if (!quad) {
        const float corners[] = {-1, -1, 3, -1, -1, 3};
        glGenVertexArrays(1, &vertexArray);
        glBindVertexArray(vertexArray);
        glGenBuffers(1, &quad);
        glBindBuffer(GL_ARRAY_BUFFER, quad);
        glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        glGenTextures(2, inputs);
        glGenFramebuffers(1, &framebuffer);
        for (Slot &slot : slots_)
            glGenTextures(2, slot.textures);
    }

    const QImage pixels = picture.convertToFormat(QImage::Format_RGBA8888);
    const QSize size = pixels.size();
    upload(inputs[0], pixels, false);
    if (masked)
        upload(inputs[1], mask.format() == QImage::Format_Grayscale8 ? mask : mask.convertToFormat(QImage::Format_Grayscale8), true);

    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(0, 0, size.width(), size.height());
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glBindVertexArray(vertexArray);

    unsigned current = inputs[0]; // the picture so far
    int drawn = 0;
    for (int i = 0; i < layers.size(); ++i) {
        Slot &slot = slots_[i];
        const Layer &layer = layers[i];
        if (slot.built != layer.source) {
            slot.built = layer.source;
            slot.havePrevious = false;
            if (slot.program)
                glDeleteProgram(slot.program);
            slot.program = build(layer.source, error);
            if (!slot.program)
                setProblem(QStringLiteral("%1 has a mistake: %2").arg(nameIn(layer.source, QStringLiteral("An effect")), error.section('\n', 0, 0)));
        }
        if (!slot.program)
            continue; // a broken effect is passed over; the others still draw
        if (slot.size != size) {
            slot.size = size;
            slot.havePrevious = false;
            for (unsigned texture : slot.textures) {
                glBindTexture(GL_TEXTURE_2D, texture);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size.width(), size.height(), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            }
        }
        const unsigned target = slot.textures[slot.turn], last = slot.havePrevious ? slot.textures[1 - slot.turn] : current;
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
        glUseProgram(slot.program);
        const unsigned bound[3] = {current, last, inputs[1]};
        const char *names[3] = {"uImage", "uPrevious", "uMask"};
        for (int unit = 0; unit < 3; ++unit) {
            glActiveTexture(GL_TEXTURE0 + unit);
            glBindTexture(GL_TEXTURE_2D, bound[unit]);
            glUniform1i(glGetUniformLocation(slot.program, names[unit]), unit);
        }
        glUniform2f(glGetUniformLocation(slot.program, "uResolution"), float(size.width()), float(size.height()));
        glUniform1f(glGetUniformLocation(slot.program, "uTime"), float(std::fmod(time, 3600.0)));
        glUniform1f(glGetUniformLocation(slot.program, "uAmount"), layer.amount);
        // Each layer rolls its own dice.
        glUniform1f(glGetUniformLocation(slot.program, "uSeed"), seedNow + float(i) * 3.7f);
        glUniform1i(glGetUniformLocation(slot.program, "uWhere"), masked ? layer.where : Everything);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        slot.turn = 1 - slot.turn;
        slot.havePrevious = true;
        current = target;
        ++drawn;
    }
    // Slots past the stack forget their effect, so its trails do not come back later.
    for (int i = layers.size(); i < mostLayers; ++i)
        slots_[i].havePrevious = false, slots_[i].built.clear();

    QImage result;
    bool failed = drawn == 0;
    if (!failed) {
        // The last layer's output is still the framebuffer's attachment.
        result = QImage(size, QImage::Format_RGBA8888);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_UNSIGNED_BYTE, result.bits());
        failed = glGetError() != GL_NO_ERROR;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
    context.doneCurrent();
    if (failed)
        return picture;
    return result.format() == picture.format() ? result : result.convertToFormat(picture.format());
}
