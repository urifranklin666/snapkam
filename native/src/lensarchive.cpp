#include "lensarchive.h"

#include <QCryptographicHash>
#include <QFile>
#include <QBuffer>
#include <QImageReader>
#include "scenerecords.h"
#include "sceneaccess.h"
#include "headmesh.h"

#include <QJsonArray>
#include <QHash>
#include <archive.h>
#include <archive_entry.h>
#include <zstd.h>
#include <QMutex>
#include <QtEndian>
#include <algorithm>
#include <memory>

using namespace scene;

namespace {
// The older Lens archive, "LZC": a header, a table of files (name, size and
// place in the unpacked data) and one Zstandard frame holding them all.
//   "LZC\0", then 32-bit values: version 1, file count, where the data
//   starts, 1, 1, unpacked size, packed size; zeros up to byte 64
//   at 64: 2, the table's size; then per file: name length, name (it starts
//   with "/"), 0, size, offset
//   at the data's start: 1, packed size, the Zstandard frame
// Worked out from the 88 such archives of the local catalog, which all have
// one frame; anything else is refused.
bool isLzc(const QByteArray &data)
{
    return data.size() >= 72 && data.startsWith(QByteArrayView("LZC\0", 4));
}

quint32 word(const QByteArray &data, qsizetype at)
{
    return at < 0 || at + 4 > data.size() ? 0 : qFromLittleEndian<quint32>(data.constData() + at);
}

QByteArray lzcMember(const QByteArray &data, const QByteArray &name, int limit)
{
    const quint32 version = word(data, 4), count = word(data, 8), start = word(data, 12), unpackedSize = word(data, 24),
                  packedSize = word(data, 28);
    if (version != 1 || count > 100000 || word(data, 16) != 1 || word(data, 20) != 1 || word(data, 64) != 2 ||
        start < 72 || qsizetype(start) + 8 > data.size() || word(data, start) != 1 || word(data, start + 4) != packedSize ||
        qsizetype(start) + 8 + qsizetype(packedSize) > data.size() || unpackedSize > 256u * 1024 * 1024)
        return {};
    // The file's place: names are compared without their leading slashes.
    const auto bare = [](QByteArray path) {
        while (path.startsWith('/'))
            path.remove(0, 1);
        return path;
    };
    const QByteArray wanted = bare(name);
    qsizetype cursor = 72, size = -1, offset = -1;
    for (quint32 i = 0; i < count; ++i) {
        const quint32 length = word(data, cursor);
        if (length > 4096 || cursor + 4 + qsizetype(length) + 12 > qsizetype(start))
            return {};
        if (bare(data.mid(cursor + 4, length)) == wanted) {
            if (size >= 0)
                return {}; // the same name twice
            size = word(data, cursor + 8 + length);
            offset = word(data, cursor + 12 + length);
        }
        cursor += 4 + length + 12;
    }
    if (size <= 0 || size > limit || offset < 0 || quint64(offset) + quint64(size) > unpackedSize)
        return {};
    // Unpacking is the slow part and members are asked for one after another: keep the last archive's data.
    static QMutex mutex;
    static QByteArray lastKey, lastData;
    const QMutexLocker lock(&mutex);
    const QByteArray key = QCryptographicHash::hash(QByteArrayView(data.constData(), std::min<qsizetype>(data.size(), start + 4096)),
                                                    QCryptographicHash::Sha1) + QByteArray::number(data.size());
    if (key != lastKey) {
        QByteArray unpacked(qsizetype(unpackedSize), Qt::Uninitialized);
        const size_t written = ZSTD_decompress(unpacked.data(), size_t(unpacked.size()), data.constData() + start + 8, packedSize);
        if (ZSTD_isError(written) || written != unpackedSize)
            return {};
        lastKey = key;
        lastData = unpacked;
    }
    return lastData.mid(offset, size);
}

// Resolve "." and ".." in a member path. Nested asset packs name members as
// "pack/uuid/../uuid/Files/File1.mesh"; the zip stores the resolved path.
QByteArray resolvedMemberName(const QByteArray &name)
{
    QList<QByteArray> parts;
    for (const QByteArray &part : name.split('/')) {
        if (part.isEmpty() || part == ".")
            continue;
        if (part == "..") {
            if (!parts.isEmpty())
                parts.removeLast();
            continue;
        }
        parts.append(part);
    }
    QByteArray joined;
    for (const QByteArray &part : parts) {
        if (!joined.isEmpty())
            joined += '/';
        joined += part;
    }
    return joined;
}

// Read one named archive member, rejecting ambiguous duplicates. All data stays in memory.
QByteArray member(const QByteArray &zipData, const QByteArray &path, int limit)
{
    const QByteArray name = resolvedMemberName(path);
    if (isLzc(zipData))
        return lzcMember(zipData, name, limit);
    using Reader = std::unique_ptr<archive, decltype(&archive_read_free)>;
    Reader zip(archive_read_new(), archive_read_free);
    if (!zip || archive_read_support_format_zip(zip.get()) != ARCHIVE_OK ||
        archive_read_open_memory(zip.get(), zipData.constData(), zipData.size()) != ARCHIVE_OK)
        return {};

    QByteArray result;
    archive_entry *entry = nullptr;
    int status;
    while ((status = archive_read_next_header(zip.get(), &entry)) == ARCHIVE_OK) {
        if (QByteArray(archive_entry_pathname(entry)) != name)
            continue;
        const auto length = archive_entry_size(entry);
        if (!result.isEmpty() || archive_entry_filetype(entry) != AE_IFREG || length <= 0 || length > limit)
            return {};
        result.resize(length);
        qsizetype consumed = 0;
        while (consumed < length) {
            const auto count = archive_read_data(zip.get(), result.data() + consumed, length - consumed);
            if (count <= 0)
                return {};
            consumed += count;
        }
    }
    return status == ARCHIVE_EOF ? result : QByteArray();
}
}

namespace {
void collectComponents(const QJsonArray &objects, QHash<QString, int> &materials, QList<QJsonArray> &scripts,
                       QList<QJsonArray> &faceComponents)
{
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        if (!field(object, "isuserenabled").value("value").toBool(true))
            continue;
        for (const auto &componentEntry : group(object, "components")) {
            const auto component = componentEntry.toObject().value("children").toArray();
            if (!field(component, "isenabled").value("value").toBool(true))
                continue;
            if (value(component, "type") == "Component.FaceSubVisual" ||
                value(component, "type") == "Component.FaceMaskVisual" ||
                value(component, "type") == "Component.RetouchVisual")
                faceComponents.append(component);
            if (value(component, "type") == "Component.ScriptComponent")
                scripts.append(component);
            if (value(component, "type") != "Component.PostEffectVisual")
                continue;
            for (const auto &slotEntry : group(component, "materials")) {
                const auto slot = slotEntry.toObject().value("children").toArray();
                const auto uid = value(group(slot, "material"), "uid");
                if (!uid.isEmpty())
                    materials.insert(uid, field(component, "renderorder").value("value").toInt(-1));
            }
        }
        collectComponents(group(object, "children"), materials, scripts, faceComponents);
    }
}
}

static bool lookupBinding(const QJsonArray &records, const QHash<QString, int> &activeMaterials,
                          QByteArray &shader, QByteArray &texture, int &order)
{
    const auto assets = group(records, "assets");
    QHash<QString, QString> textures;
    QString shaderPath, textureUid;
    for (const auto &entry : assets) {
        const auto asset = entry.toObject().value("children").toArray();
        const auto provider = group(asset, "provider");
        if (value(asset, "type") == "Asset.Texture" && value(provider, "type") == "Provider.FileTextureProvider") {
            const auto uid = value(asset, "uid");
            if (textures.contains(uid))
                return false;
            textures.insert(uid, filePath(provider));
        }
        if (value(asset, "type") != "Asset.Material" || !activeMaterials.contains(value(asset, "uid")))
            continue;
        for (const auto &passEntry : group(asset, "passes")) {
            const auto pass = passEntry.toObject().value("children").toArray();
            const auto shaderProvider = group(pass, "provider");
            auto path = filePath(shaderProvider);
            if (path.startsWith("/system/"))
                path.remove(0, 1);
            const bool lookup2 = path == "system/shaders/lookup2.glsl";
            if (value(shaderProvider, "type") != "Provider.FileShaderProvider" ||
                (!lookup2 && !(path.startsWith("Files/") && path.endsWith("/lookup.glsl"))))
                continue;
            if (lookup2 && !field(pass, "defines").value("value").toArray().contains("NOMASK"))
                return false;
            if (!shaderPath.isEmpty())
                return false;
            shaderPath = path;
            order = activeMaterials.value(value(asset, "uid"), -1);
            for (const auto &propEntry : group(pass, "properties")) {
                const auto prop = propEntry.toObject().value("children").toArray();
                if (lookup2 && value(prop, "name") == "baseColor" &&
                    field(prop, "value").value("value").toArray() != QJsonArray{1, 1, 1, 1})
                    return false;
                if (value(prop, "name") == "baseTex" && value(prop, "type") == "texture") {
                    if (!textureUid.isEmpty())
                        return false;
                    textureUid = value(group(prop, "value"), "uid");
                }
            }
        }
    }
    const auto texturePath = textures.value(textureUid);
    if (textureUid.isEmpty() || !texturePath.startsWith("Files/"))
        return false;
    shader = shaderPath.toUtf8();
    texture = texturePath.toUtf8();
    return true;
}

bool resolveLookupPass(QByteArrayView scene, QByteArray &shader, QByteArray &texture)
{
    QString error;
    const auto records = decodeSceneRecords(scene, error).value("records").toArray();
    QHash<QString, int> activeMaterials;
    QList<QJsonArray> scripts, faces;
    collectComponents(group(records, "sceneobjects"), activeMaterials, scripts, faces);
    int order = -1;
    return lookupBinding(records, activeMaterials, shader, texture, order);
}

static QJsonArray findObject(const QJsonArray &objects, const QString &uid)
{
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        if (value(object, "uid") == uid)
            return object;
        const auto nested = findObject(group(object, "children"), uid);
        if (!nested.isEmpty())
            return nested;
    }
    return {};
}

static QList<LensLook> resolveTapLooks(const QByteArray &zip, const QJsonArray &records,
    const QHash<QString, QJsonArray> &assets, const QList<QJsonArray> &scripts, int lastVideoOrder)
{
    for (const auto &script : scripts) {
        const auto includes = group(script, "includes");
        const auto inputs = group(script, "scriptObjects");
        if (includes.size() != 1 || inputs.size() != 1)
            continue;
        const auto include = includes.first().toObject().value("children").toArray();
        const auto asset = assets.value(value(group(include, "script"), "uid"));
        const auto path = filePath(group(asset, "provider"));
        if (!path.startsWith("Files/") || QCryptographicHash::hash(member(zip, path.toUtf8(), 65536),
            QCryptographicHash::Sha256).toHex() != "ea875dbd5e791ef95dc3c7f8d5d21dc156022505ada7e737af04e80521d9c4b6")
            continue;
        const auto input = inputs.first().toObject().value("children").toArray();
        if (value(input, "name") != "Element")
            return {};
        const auto uid = value(group(input, "scriptObject"), "uid");
        for (const auto &entry : group(group(script, "valuesManager"), "values")) {
            const auto data = entry.toObject().value("children").toArray();
            if (value(data, "uid") != uid || value(data, "valuesTypeName") != "SceneObject")
                continue;
            const auto elements = group(data, "value");
            if (elements.size() != 6)
                return {};
            QList<LensLook> looks;
            for (const auto &element : elements) {
                const auto item = element.toObject().value("children").toArray();
                const auto object = findObject(group(records, "sceneobjects"), value(group(item, "value"), "uid"));
                if (object.isEmpty())
                    return {};
                const auto components = group(object, "components");
                if (components.isEmpty() && group(object, "children").isEmpty()) {
                    looks.append({QStringLiteral("Default"), {}});
                    continue;
                }
                if (components.size() != 1 || !group(object, "children").isEmpty())
                    return {};
                const auto component = components.first().toObject().value("children").toArray();
                const auto slotsList = group(component, "materials");
                if (value(component, "type") != "Component.PostEffectVisual" || slotsList.size() != 1)
                    return {};
                const auto slot = slotsList.first().toObject().value("children").toArray();
                const auto material = value(group(slot, "material"), "uid");
                const int order = field(component, "renderorder").value("value").toInt(-1);
                int lookupOrder = -1;
                QByteArray shader, texture;
                if (order <= lastVideoOrder || !lookupBinding(records, {{material, order}}, shader, texture, lookupOrder)
                    || shader != "system/shaders/lookup2.glsl")
                    return {};
                const auto png = member(zip, texture, 256 * 1024);
                if (png.isEmpty())
                    return {};
                looks.append({value(object, "name"), png});
            }
            return looks;
        }
    }
    return {};
}

static bool resolveRetouch(const QByteArray &zip, const QHash<QString, QJsonArray> &assets,
                           const QList<QJsonArray> &scripts, const QHash<QString, int> &activeMaterials,
                           RetouchSettings &settings)
{
    auto matches = [&](const QJsonArray &asset, const char *digest) {
        const auto path = filePath(group(asset, "provider")).toUtf8();
        return path.startsWith("Files/") &&
               QCryptographicHash::hash(member(zip, path, 64 * 1024), QCryptographicHash::Sha256).toHex() == digest;
    };
    for (const auto &script : scripts) {
        const auto includes = group(script, "includes");
        if (includes.size() != 1)
            continue;
        const auto include = includes.first().toObject().value("children").toArray();
        const auto source = assets.value(value(group(include, "script"), "uid"));
        if (!matches(source, "a883617211d36f53d17dc04fd4888a90079514fbe71eaa0d15631e2633b926f6"))
            continue;

        QHash<QString, QString> inputs;
        for (const auto &entry : group(script, "scriptObjects")) {
            const auto input = entry.toObject().value("children").toArray();
            const auto name = value(input, "name");
            if (inputs.contains(name))
                return false;
            inputs.insert(name, value(group(input, "scriptObject"), "uid"));
        }
        const auto camera = assets.value(inputs.value("inputTexture"));
        if (value(group(camera, "provider"), "type") != "Provider.CameraTextureProvider" ||
            !activeMaterials.contains(inputs.value("smooth")) || !settings.blurSize.isEmpty())
            return false;

        const struct { const char *input; const char *digest; } stages[] = {
            {"blurPass1", "61bde769592b333d0f36fffbcf566e6c1017a6c7eae59d0e297042c9e8a19609"},
            {"blurPass2", "78e54c6d155d4d43175379271784621a2f5e44b26ea8ee7fb772d1415f362b62"},
            {"smooth", "aaa33e45ad5e9423a2d48a00908d5c1c040ddf626f320ce2cbfb697b66047a01"}
        };
        for (const auto &stage : stages) {
            const auto material = assets.value(inputs.value(stage.input));
            const auto passes = group(material, "passes");
            if (value(material, "type") != "Asset.Material" || passes.size() != 1 ||
                !matches(passes.first().toObject().value("children").toArray(), stage.digest))
                return false;
        }
        double alpha = -1;
        for (const auto &entry : group(group(script, "valuesManager"), "values")) {
            const auto data = entry.toObject().value("children").toArray();
            if (value(data, "uid") == inputs.value("alpha") && value(data, "type") == "Value.FloatValue")
                alpha = field(data, "value").value("value").toDouble(-1);
        }
        if (!(alpha >= 0 && alpha <= 1))
            return false;
        settings.intensity = alpha;
        settings.blurSize = QSize(90, 160); // RenderTargetProvider.resolution in the verified script.
    }
    return true;
}

static bool resolveVignette(const QByteArray &zip, const QHash<QString, QJsonArray> &assets,
                            const QHash<QString, int> &activeMaterials, QImage &gain)
{
    for (auto it = activeMaterials.cbegin(); it != activeMaterials.cend(); ++it) {
        const auto &uid = it.key();
        const auto material = assets.value(uid);
        if (value(material, "name") != "Resources/Materials/Vignette")
            continue;
        const auto passes = group(material, "passes");
        if (!gain.isNull() || passes.size() != 1)
            return false;
        const auto pass = passes.first().toObject().value("children").toArray();
        const auto path = filePath(group(pass, "provider")).toUtf8();
        if (field(pass, "blendmode").value("value").toInt() != 10 ||
            QCryptographicHash::hash(member(zip, path, 128 * 1024), QCryptographicHash::Sha256).toHex() !=
            "b19b4d510aa8e833c3842d0d6f19bc211148b296224fce14ceaff80b4c0b7517")
            return false;
        QHash<QString, QJsonArray> props;
        for (const auto &entry : group(pass, "properties")) {
            const auto prop = entry.toObject().value("children").toArray();
            props.insert(value(prop, "name"), prop);
        }
        const auto vector = [&](const QString &name) {
            return field(props.value(name), "value").value("value").toArray();
        };
        const auto color = vector("baseColor");
        const auto base = props.value("baseTex");
        if (color.size() != 4 || color[0] != 1 || color[1] != 1 || color[2] != 1 ||
            !color[3].isDouble() || color[3].toDouble() < 0 || color[3].toDouble() > 1 ||
            vector("uv2Offset") != QJsonArray{0,1} || vector("uv2Scale") != QJsonArray{2,2} ||
            field(base, "wrapmodeU").value("value").toInt() != 2 ||
            field(base, "wrapmodeV").value("value").toInt() != 2)
            return false;
        const auto texture = assets.value(value(group(base, "value"), "uid"));
        const auto provider = group(texture, "provider");
        if (value(provider, "type") != "Provider.FileTextureProvider")
            return false;
        auto png = member(zip, filePath(provider).toUtf8(), 64 * 1024);
        QBuffer buffer(&png);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer, "png");
        if (reader.size() != QSize(32,32))
            return false;
        const auto image = reader.read();
        if (image.isNull() || !image.isGrayscale())
            return false;
        gain = vignetteGain(image, color[3].toDouble());
    }
    return true;
}

static bool readCoordinates(const QJsonArray &data, FacePoints &out)
{
    if (data.size() != int(out.size()))
        return false;
    for (int i = 0; i < data.size(); ++i) {
        const auto pair = data[i].toArray();
        if (pair.size() != 2 || !pair[0].isDouble() || !pair[1].isDouble())
            return false;
        out[i] = QPointF(pair[0].toDouble(), pair[1].toDouble());
    }
    return true;
}

static bool resolveFaceLayers(const QByteArray &zip, const QHash<QString, QJsonArray> &assets,
                              const QList<QJsonArray> &components, QList<FaceLayer> &layers)
{
    QHash<QString, QImage> images;
    auto loadImage = [&](const QString &uid) -> QImage {
        if (images.contains(uid))
            return images.value(uid);
        const auto provider = group(assets.value(uid), "provider");
        if (value(provider, "type") != "Provider.FileTextureProvider")
            return {};
        auto path = filePath(provider);
        if (path.startsWith("/system/"))
            path.remove(0, 1);
        auto data = member(zip, path.toUtf8(), 2 * 1024 * 1024);
        QBuffer buffer(&data);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer);
        const QSize size = reader.size();
        if (size.isEmpty() || size.width() > 2048 || size.height() > 2048)
            return {};
        const QImage image = reader.read().convertToFormat(QImage::Format_RGBA8888);
        images.insert(uid, image);
        return image;
    };
    for (const auto &component : components) {
        const auto slotsList = group(component, "materials");
        if (slotsList.size() != 1)
            continue;
        const auto slot = slotsList.first().toObject().value("children").toArray();
        const auto material = assets.value(value(group(slot, "material"), "uid"));
        const auto passes = group(material, "passes");
        if (passes.size() != 1)
            continue;
        const auto pass = passes.first().toObject().value("children").toArray();
        QString shader = filePath(group(pass, "provider"));
        if (shader.startsWith("/system/"))
            shader.remove(0, 1);
        const auto defines = field(pass, "defines").value("value").toArray();
        const auto landmarks = group(component, "landmarks");
        const bool faceMask = value(component, "type") == "Component.FaceMaskVisual";
        const bool flat = shader == "system/shaders/flat.glsl" || (faceMask && shader.endsWith("/flat.glsl"));
        const bool uber = shader.endsWith("/uber.glsl");
        const bool retouch = value(component, "type") == "Component.RetouchVisual" &&
                             shader == "system/shaders/retouch.glsl";
        const bool masked = defines.contains("ENABLE_OPACITY_TEX");
        const bool soft = (flat || uber) && defines.contains("BLEND_MODE_SOFT_LIGHT") &&
                          (defines.contains("NOMASK") || (faceMask && masked));
        const bool hue = faceMask && flat && masked && defines.contains("BLEND_MODE_HUE");
        const bool multiply = flat && field(pass, "blendmode").value("value").toInt(-1) == 10 &&
                              defines.contains("ENABLE_OPACITY_TEX");
        const bool camera = uber && defines.contains("ENABLE_OPACITY_TEX") &&
                            field(landmarks, "useOriginalTextureCoords").value("value").toBool();
        if (!soft && !hue && !multiply && !camera && !retouch)
            continue;
        const auto digest = QCryptographicHash::hash(member(zip, shader.toUtf8(), 256 * 1024),
                                                       QCryptographicHash::Sha256).toHex();
        if ((flat && digest != "d42d6a360f1260dbff632c98b9b6fd303e97e1cc9dc46b6e6ab511802012efc7" &&
             digest != "08adde4d689654aba1336c9df24853f791910e8d922ce076fe420a152ba0f5e4") ||
            (uber && digest != "b19b4d510aa8e833c3842d0d6f19bc211148b296224fce14ceaff80b4c0b7517") ||
            (retouch && digest != "e3b8f7516520f93f1220b9fc790ae6c0cfa47a8549c633c95f2101f560d799c3" &&
             digest != "b0b71a1d629ab1ca67c1cd05985150d4a7d3344c2dac9218573f66ce4d020093"))
            return false;
        FaceLayer layer;
        layer.order = field(component, "renderorder").value("value").toInt();
        layer.faceIndex = field(landmarks, "faceIndex").value("value").toInt(-1);
        layer.drawMouth = field(landmarks, "drawMouth").value("value").toBool();
        if (camera && field(landmarks, "originalFaceIndex").value("value").toInt(-1) != layer.faceIndex)
            continue;
        layer.blend = soft ? FaceLayer::Blend::SoftLight : FaceLayer::Blend::Multiply;
        if (hue)
            layer.blend = FaceLayer::Blend::Hue;
        if (camera)
            layer.blend = FaceLayer::Blend::Camera;
        if (retouch)
            layer.blend = FaceLayer::Blend::Retouch;
        if (layer.faceIndex < 0 || layer.faceIndex > 1 ||
            !field(landmarks, "useStandardIndices").value("value").toBool() ||
            !readCoordinates(field(landmarks, "texCoords").value("value").toArray(), layer.uv) ||
            !readCoordinates(field(landmarks, "maskCoords").value("value").toArray(), layer.maskUv))
            return false;
        for (const auto &entry : group(pass, "properties")) {
            const auto prop = entry.toObject().value("children").toArray();
            const auto name = value(prop, "name");
            if (name == "baseColor") {
                const auto color = field(prop, "value").value("value").toArray();
                if (color.size() != 4 || color[0] != 1 || color[1] != 1 || color[2] != 1)
                    return false;
                layer.opacity = color[3].toDouble(-1);
            } else if (name == "baseTex" || name == "opacityTex") {
                const auto uid = value(group(prop, "value"), "uid");
                const bool base = name == "baseTex";
                (base ? layer.mirrorTextureU : layer.mirrorMaskU) =
                    field(prop, "wrapmodeU").value("value").toInt() == 2;
                if (base && camera) {
                    if (value(group(assets.value(uid), "provider"), "type") != "Provider.CameraTextureProvider")
                        return false;
                } else {
                    (base ? layer.texture : layer.mask) = loadImage(uid);
                }
            }
        }
        if (retouch) {
            auto strength = [&](const QString &name) {
                return field(component, name).value("value").toDouble(-1);
            };
            layer.softSkin = strength("softSkinIntensity");
            layer.skinRadius = strength("softSkinRadius");
            layer.sharpenEyes = strength("sharpenEyeIntensity");
            layer.whitenEyes = strength("eyeWhiteningIntensity");
            layer.whitenTeeth = strength("teethWhiteningIntensity");
            if (!(layer.softSkin >= 0 && layer.softSkin <= 2))
                return false;
            for (double v : {layer.sharpenEyes, layer.whitenEyes, layer.whitenTeeth})
                if (!(v >= 0 && v <= 1))
                    return false;
            if (!(layer.skinRadius > 0 && layer.skinRadius <= 1))
                return false;
            layer.mask = loadImage(value(group(component, "maskTexture"), "uid"));
            layer.texture = loadImage(value(group(component, "lookupTexture"), "uid"));
            if (layer.texture.size() != QSize(512, 512))
                return false;
            layer.opacity = 1;
        }
        if (!(layer.opacity >= 0 && layer.opacity <= 1) || (!camera && layer.texture.isNull()) ||
            ((masked || retouch) && layer.mask.isNull()))
            return false;
        layers.append(layer);
    }
    std::stable_sort(layers.begin(), layers.end(), [](const auto &a, const auto &b) { return a.order < b.order; });
    return true;
}

QByteArray archivedLookupPng(const QString &path, QString &error, LensSettings *effects)
{
    constexpr int limit = 16 * 1024 * 1024;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > limit) {
        error = QStringLiteral("Could not read Lens archive (16 MiB limit).");
        return {};
    }
    const auto data = file.read(limit + 1);
    QByteArray shader, texture;
    const auto sceneData = member(data, "scene.scn", 2 * 1024 * 1024);
    const auto tree = decodeSceneRecords(sceneData, error);
    const auto records = tree.value("records").toArray();
    QHash<QString, int> materials;
    QList<QJsonArray> scripts, faces;
    collectComponents(group(records, "sceneobjects"), materials, scripts, faces);
    int lookupOrder = -1;
    if (data.size() > limit || !lookupBinding(records, materials, shader, texture, lookupOrder)) {
        error = QStringLiteral("Unsupported Lens archive or invalid scene lookup mapping.");
        return {};
    }
    const auto code = member(data, shader, 64 * 1024);
    const bool lookup2 = shader == "system/shaders/lookup2.glsl";
    const auto expected = lookup2 ? "c5c288e087a096b5416ddf43dde4a45553a82291bfadbc3d64bbb48bd3abbf75"
                                  : "1ca3dbdcbd41c9d00213fd01b8d696ac473a2e2e9f6c6da6a96527e3c0abb91e";
    if (QCryptographicHash::hash(code, QCryptographicHash::Sha256).toHex() != expected) {
        error = QStringLiteral("Unsupported color lookup shader.");
        return {};
    }
    QHash<QString, QJsonArray> assets;
    for (const auto &entry : group(records, "assets")) {
        const auto asset = entry.toObject().value("children").toArray();
        const auto uid = value(asset, "uid");
        if (assets.contains(uid)) {
            error = QStringLiteral("Duplicate asset UID.");
            return {};
        }
        assets.insert(uid, asset);
    }
    LensSettings settings;
    if (lookup2 && lookupOrder < 0) {
        error = QStringLiteral("Missing render order for the Lens lookup pass.");
        return {};
    }
    settings.lookupOrder = lookup2 ? lookupOrder : -1;
    settings.partialEffects = lookup2 && materials.size() > 1;
    for (auto it = materials.cbegin(); it != materials.cend(); ++it) {
        const auto passes = group(assets.value(it.key()), "passes");
        if (passes.size() != 1 || it.value() < 0)
            continue;
        const auto pass = passes.first().toObject().value("children").toArray();
        const auto path = filePath(group(pass, "provider"));
        if (!path.startsWith("Files/") || !path.endsWith("/uber.glsl"))
            continue;
        const auto digest = QCryptographicHash::hash(member(data, path.toUtf8(), 256 * 1024),
            QCryptographicHash::Sha256).toHex();
        QHash<QString, double> values;
        for (const auto &entry : group(pass, "properties")) {
            const auto property = entry.toObject().value("children").toArray();
            const auto scalar = field(property, "value").value("value");
            if (scalar.isDouble())
                values.insert(value(property, "name"), scalar.toDouble());
        }
        const auto zero = [&](const QString &name) { return values.contains(name) && values.value(name) == 0; };
        if (digest == "bb20b063f0f5a1846d7fb5a056a48bac1a1d89d5633326d09a3a38c2e91e87c6"
            && zero("Intensity") && zero("distortionIntensity")) {
            const auto aberration = values.value("chromaticAberration", -1);
            if (aberration >= 0 && aberration <= 10)
                settings.videoPasses.append({VideoPass::Kind::AnalogTv, it.value(), float(aberration)});
        }
        if (digest == "286164da3cb3fa56118e0450863fb9cb6069c7058325b27ac8db55d2ad0ad413"
            && zero("amplitude") && zero("chromaticAberration")) {
            const auto saturation = values.value("saturation", -1);
            if (saturation >= 0 && saturation <= 10)
                settings.videoPasses.append({VideoPass::Kind::Vhs, it.value(), float(saturation)});
        }
    }
    std::sort(settings.videoPasses.begin(), settings.videoPasses.end(),
        [](const auto &a, const auto &b) { return a.order < b.order; });
    if (lookup2)
        settings.looks = resolveTapLooks(data, records, assets, scripts, 9);
    if (!resolveRetouch(data, assets, scripts, materials, settings.retouch)) {
        error = QStringLiteral("Unsupported retouch bindings in Lens archive.");
        return {};
    }
    if (!resolveFaceLayers(data, assets, faces, settings.faceLayers)) {
        error = QStringLiteral("Invalid face material or landmark mapping.");
        return {};
    }
    settings.faceWarps = readFaceWarps(records);
    const auto tail = QByteArrayView(sceneData).sliced(tree.value("recordEnd").toInteger());
    const auto read = [&](const QByteArray &name, int limit) { return member(data,name,limit); };
    if (lookup2)
        settings.eyeMeshes = readEyeMeshes(group(records, "sceneobjects"), assets, read, settings.faceProjections);
    if (!readHeadMeshes(group(records,"sceneobjects"),assets,tail,read,settings.headMeshes)) {
        error = QStringLiteral("Invalid head mesh or skeletal animation in Lens archive.");
        return {};
    }
    if (!resolveVignette(data, assets, materials, settings.vignetteGain)) {
        error = QStringLiteral("Unsupported vignette bindings in Lens archive.");
        return {};
    }
    if (effects)
        *effects = settings;
    auto png = member(data, texture, 64 * 1024);
    if (png.isEmpty())
        error = QStringLiteral("Missing or invalid lookup texture member.");
    return png;
}

QByteArray archiveMember(const QByteArray &zipData, const QByteArray &name, int limit)
{
    return member(zipData, name, limit);
}
