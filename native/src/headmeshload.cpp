#include "headmesh.h"
#include "sceneaccess.h"
#include "scenerecords.h"
#include <QtEndian>
#include <QBuffer>
#include <QCryptographicHash>
#include <QImageReader>
#include <cmath>
#include <cstring>

using namespace scene;

namespace {
float readFloat(const char *bytes)
{
    const auto bits = qFromLittleEndian<quint32>(bytes);
    float result;
    std::memcpy(&result, &bits, 4);
    return result;
}

QJsonArray arrayValue(const QJsonArray &fields, const QString &key)
{
    return field(fields, key).value("value").toArray();
}

QVector3D vector3(const QJsonArray &data)
{
    return { float(data.at(0).toDouble()), float(data.at(1).toDouble()), float(data.at(2).toDouble()) };
}

QQuaternion rotation(const QJsonArray &data)
{
    return { float(data.at(3).toDouble()), float(data.at(0).toDouble()), float(data.at(1).toDouble()),
        float(data.at(2).toDouble()) };
}

int integer(const QJsonArray &fields, const QString &key)
{
    return field(fields, key).value("value").toInt(-1);
}

QByteArrayView blob(const QJsonObject &record, QByteArrayView tail, int stride)
{
    const qint64 offset = record.value("tailOffset").toInteger(-1);
    const qint64 count = record.value("count").toInteger(-1);
    if (offset < 0 || offset > tail.size() || count < 0 || count > (tail.size() - offset) / stride)
        return { };
    return tail.sliced(offset, count * stride);
}

bool readWing(QByteArrayView data, WingMesh &mesh)
{
    QString error;
    const auto tree = decodeSceneRecords(data, error);
    if (tree.isEmpty())
        return false;
    const auto records = tree.value("records").toArray();
    const auto tail = data.sliced(tree.value("recordEnd").toInteger());
    const auto layout = group(records, "vertexlayout");
    if (integer(layout, "vertexSize") != 64 || integer(records, "indexType") != 1
        || integer(records, "topology") != 0)
        return false;
    QHash<QString, int> offsets;
    for (const auto &entry : group(layout, "attributes")) {
        const auto attr = entry.toObject().value("children").toArray();
        if (integer(attr, "type") == 5)
            offsets.insert(value(attr, "semantic"), integer(attr, "offset"));
    }
    if (offsets.value("position", -1) != 0 || offsets.value("normal", -1) != 12
        || offsets.value("texture0", -1) != 40 || offsets.value("boneData", -1) != 48)
        return false;
    const auto vertices = blob(field(records, "vertices"), tail, 1);
    const auto indices = blob(field(records, "indices"), tail, 1);
    if (vertices.isEmpty() || vertices.size() % 64 || indices.isEmpty() || indices.size() % 6)
        return false;
    const auto groups = group(records, "rgroups");
    if (groups.size() != 1)
        return false;
    const auto range = groups.first().toObject().value("children").toArray();
    if (integer(range, "indexOffset") != 0 || integer(range, "indexCount") != indices.size() / 2)
        return false;
    const auto bones = group(records, "skinbones");
    for (const auto &entry : group(range, "bonesremaping")) {
        int i = integer(entry.toObject().value("children").toArray(), "boneIndex");
        if (i < 0 || i >= bones.size())
            return false;
        const auto bone = bones[i].toObject().value("children").toArray();
        const auto matrix = arrayValue(bone, "invtm");
        if (matrix.size() != 16)
            return false;
        SkinBinding bind;
        bind.name = value(bone, "boneName");
        for (int n = 0; n < 16; ++n)
            bind.inverseBind(n % 4, n / 4) = matrix[n].toDouble();
        mesh.binds.append(bind);
    }
    for (int i = 0; i < vertices.size(); i += 64) {
        const auto *v = vertices.data() + i;
        MeshVertex vert;
        vert.position = { readFloat(v), readFloat(v + 4), readFloat(v + 8) };
        vert.normal = { readFloat(v + 12), readFloat(v + 16), readFloat(v + 20) };
        if (!std::isfinite(vert.normal.lengthSquared()))
            return false;
        vert.uv = { readFloat(v + 40), readFloat(v + 44) };
        if (!qIsFinite(vert.position.lengthSquared()) || !qIsFinite(vert.uv.x()) || !qIsFinite(vert.uv.y()))
            return false;
        for (int j = 0; j < 4; ++j) {
            vert.packedBones[j] = readFloat(v + 48 + 4 * j);
            if (!(vert.packedBones[j] >= 0 && vert.packedBones[j] < mesh.binds.size()))
                return false;
        }
        mesh.vertices.append(vert);
    }
    for (int i = 0; i < indices.size(); i += 2) {
        const auto index = qFromLittleEndian<quint16>(indices.data() + i);
        if (index >= mesh.vertices.size())
            return false;
        mesh.indices.append(index);
    }
    return true;
}

class RigReader {
public:
    const QHash<QString, QJsonArray> &assets;
    QByteArrayView tail;
    const ArchiveRead &read;
    QHash<QString, WingMesh> meshes;

    QImage texture(const QString &uid) const
    {
        const auto provider = group(assets.value(uid), "provider");
        if (value(provider, "type") != "Provider.FileTextureProvider")
            return { };
        auto bytes = read(filePath(provider).toUtf8(), 2 * 1024 * 1024);
        QBuffer buffer(&bytes);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer);
        const auto size = reader.size();
        if (size.isEmpty() || size.width() > 2048 || size.height() > 2048)
            return { };
        return reader.read().convertToFormat(QImage::Format_RGBA8888);
    }

    HeadLighting rootLighting(const QJsonArray &objects) const
    {
        HeadLighting lighting;
        for (const auto &entry : objects) {
            const auto object = entry.toObject().value("children").toArray();
            if (!field(object, "isuserenabled").value("value").toBool(true))
                continue;
            for (const auto &c : group(object, "components")) {
                const auto comp = c.toObject().value("children").toArray();
                if (value(comp, "type") != "Component.LightSource"
                    || !field(comp, "isenabled").value("value").toBool(true))
                    continue;
                if (integer(comp, "lighttype") == 2) {
                    lighting.lightDirection
                        = rotation(arrayValue(object, "rotation")).rotatedVector({ 0, 0, 1 });
                    if (field(comp, "castsShadows").value("value").toBool()) {
                        lighting.shadowColor = vector3(arrayValue(comp, "shadowColor"));
                        lighting.shadowDensity = field(comp, "shadowDensity").value("value").toDouble();
                        lighting.shadowBlurRadius = field(comp, "shadowBlurRadius").value("value").toDouble();
                        lighting.shadowTextureSize = integer(comp, "shadowTextureSize");
                    }
                    lighting.lightColor = vector3(arrayValue(comp, "color"))
                        * field(comp, "intensity").value("value").toDouble();
                }
                if (!field(comp, "useEnvmap").value("value").toBool())
                    continue;
                lighting.diffuse = texture(value(group(comp, "diffuseEnvTexture"), "uid"));
                const auto spec = texture(value(group(comp, "specularEnvTexture"), "uid"));
                lighting.exposure = field(comp, "envmapExposure").value("value").toDouble(1);
                lighting.rotationDegrees = field(comp, "envmapRotation").value("value").toDouble();
                // A 2:1 panorama occupies the top. Prefiltered levels pack left-to-right beneath it.
                int width = spec.width();
                if (width < 64 || spec.height() != width * 3 / 4)
                    continue;
                lighting.specularMips.append(spec.copy(0, 0, width, width / 2));
                int left = 0;
                for (int size = width / 2; size >= 2 && lighting.specularMips.size() < 6; size /= 2) {
                    lighting.specularMips.append(spec.copy(left, width / 2, size, size / 2));
                    left += size;
                }
            }
        }
        return lighting;
    }

    bool visit(const QJsonArray &objects, int face, QList<HeadMeshInstance> &instances)
    {
        for (const auto &entry : objects) {
            const auto object = entry.toObject().value("children").toArray();
            if (!field(object, "isuserenabled").value("value").toBool(true))
                continue;
            int bound = face;
            QJsonArray mixer, skin;
            for (const auto &entry : group(object, "components")) {
                const auto comp = entry.toObject().value("children").toArray();
                if (!field(comp, "isenabled").value("value").toBool(true))
                    continue;
                const auto type = value(comp, "type");
                if (type == "Component.Head" && integer(comp, "attachmentPointType") == 0)
                    bound = integer(comp, "faceIndex");
                if (type == "Component.Skin")
                    skin = comp;
                if (type == "Component.AnimationMixer")
                    mixer = comp;
            }
            if (bound >= 0 && bound < 2 && !skin.isEmpty() && !mixer.isEmpty()
                && value(object, "name").startsWith("butterfly_to_studio")) {
                HeadMeshInstance instance;
                instance.faceIndex = bound;
                instance.local.translate(vector3(arrayValue(object, "position")));
                instance.local.rotate(rotation(arrayValue(object, "rotation")));
                instance.local.scale(vector3(arrayValue(object, "scale")));
                const auto clips = group(mixer, "clips");
                if (clips.size() != 1)
                    return false;
                const auto clip = clips.first().toObject().value("children").toArray();
                const float fps = field(clip, "fps").value("value").toDouble();
                if (!(fps > 0))
                    return false;
                instance.duration = (integer(clip, "to") - integer(clip, "from")) / fps;
                instance.speed = field(clip, "speedRatio").value("value").toDouble();
                instance.offsetSeconds = integer(clip, "offset") / fps;
                if (!(instance.duration > 0 && instance.speed > 0)
                    || !readChildren(group(object, "children"), -1, instance) || instance.wings.size() != 2)
                    return false;
                for (auto &wing : instance.wings)
                    for (const auto &bind : wing.binds) {
                        const auto it = std::find_if(instance.rig.begin(), instance.rig.end(),
                            [&](const RigBone &bone) { return bone.name == bind.name; });
                        if (it == instance.rig.end())
                            return false;
                        wing.rigIndices.append(int(it - instance.rig.begin()));
                    }
                instances.append(std::move(instance));
            } else if (!visit(group(object, "children"), bound, instances))
                return false;
        }
        return true;
    }

    bool readChildren(const QJsonArray &objects, int parent, HeadMeshInstance &instance)
    {
        for (const auto &entry : objects) {
            const auto object = entry.toObject().value("children").toArray();
            if (!field(object, "isuserenabled").value("value").toBool(true))
                continue;
            RigBone bone;
            bone.name = value(object, "name");
            bone.parent = parent;
            bone.translation = vector3(arrayValue(object, "position"));
            bone.rotation = rotation(arrayValue(object, "rotation"));
            bone.scale = vector3(arrayValue(object, "scale"));
            for (const auto &entry : group(object, "components")) {
                const auto comp = entry.toObject().value("children").toArray();
                if (!field(comp, "isenabled").value("value").toBool(true))
                    continue;
                if (value(comp, "type") == "Component.Animation") {
                    const auto layers = group(comp, "animationLayers");
                    if (layers.size() != 1)
                        return false;
                    const auto layer = assets.value(
                        value(group(layers.first().toObject().value("children").toArray(), "layer"), "uid"));
                    const auto track = assets.value(value(group(layer, "rot"), "uid"));
                    if (!track.isEmpty()) {
                        if (value(track, "type") != "Asset.QuaternionAnimationTrack_KeyFramed")
                            return false;
                        const auto keys = blob(field(track, "keys"), tail, 20);
                        if (keys.isEmpty())
                            return false;
                        for (int i = 0; i < keys.size(); i += 20) {
                            const char *k = keys.data() + i;
                            const float time = readFloat(k);
                            const QQuaternion q(
                                readFloat(k + 16), readFloat(k + 4), readFloat(k + 8), readFloat(k + 12));
                            if (!std::isfinite(time)
                                || !(q.lengthSquared() > 0.5f && q.lengthSquared() < 1.5f)
                                || (!bone.rotations.isEmpty() && time <= bone.rotations.last().time))
                                return false;
                            bone.rotations.append({ time, q.normalized() });
                        }
                    }
                }
                if (value(comp, "type") == "Component.RenderMeshVisual"
                    && integer(comp, "meshShadowMode") == 2 && bone.name == "anim_shadow") {
                    const auto mesh = assets.value(value(group(comp, "mesh"), "uid"));
                    const auto data = read(filePath(group(mesh, "provider")).toUtf8(), 64 * 1024);
                    // The verified four-vertex receiver is a unit square in its local XZ plane.
                    if (QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex()
                        == "76a697aa05767a91d316562a3b6aa32021a7fde28fe1106b1b7426c7ad29d7c1") {
                        instance.receiverBone = instance.rig.size();
                        instance.receiverXZ = { -0.5, -0.5, 1, 1 };
                    }
                }
                if (value(comp, "type") == "Component.RenderMeshVisual"
                    && (bone.name == "wing_lt" || bone.name == "wing_rt")) {
                    const QString meshId = value(group(comp, "mesh"), "uid");
                    const auto materials = group(comp, "materials");
                    if (materials.isEmpty())
                        return false;
                    const auto materialId = value(
                        group(materials.first().toObject().value("children").toArray(), "material"), "uid");
                    const QString key = meshId + "@" + materialId;
                    if (!meshes.contains(key)) {
                        WingMesh wing;
                        if (!readWing(
                                read(filePath(group(assets.value(meshId), "provider")).toUtf8(), 512 * 1024),
                                wing))
                            return false;
                        const auto passes = group(assets.value(materialId), "passes");
                        if (passes.size() != 1)
                            return false;
                        const auto pass = passes.first().toObject().value("children").toArray();
                        const auto shader = read(filePath(group(pass, "provider")).toUtf8(), 256 * 1024);
                        if (QCryptographicHash::hash(shader, QCryptographicHash::Sha256).toHex()
                            != "b19b4d510aa8e833c3842d0d6f19bc211148b296224fce14ceaff80b4c0b7517")
                            return false;
                        QImage parameters;
                        QString baseUid, rimUid;
                        float roughness = 1, metallic = 1;
                        for (const auto &entry : group(pass, "properties")) {
                            const auto prop = entry.toObject().value("children").toArray();
                            const auto name = value(prop, "name");
                            const auto uid = value(group(prop, "value"), "uid");
                            const auto v = field(prop, "value").value("value");
                            if (name == "baseTex") {
                                baseUid = uid;
                                wing.texture = texture(uid);
                            } else if (name == "opacityTex")
                                wing.opacity = texture(uid);
                            else if (name == "rimColorTex")
                                rimUid = uid;
                            else if (name == "rimIntensity")
                                wing.rimIntensity = v.toDouble();
                            else if (name == "rimExponent")
                                wing.rimExponent = v.toDouble();
                            else if (name == "rimColor")
                                wing.rimColor = vector3(v.toArray());
                            else if (name == "metallic")
                                metallic = v.toDouble();
                            else if (name == "roughness")
                                roughness = v.toDouble();
                            else if (name == "materialParamsTex")
                                parameters = texture(uid);
                        }
                        if (parameters.size() != QSize(1, 1) || baseUid != rimUid)
                            return false;
                        const auto *params = parameters.constBits();
                        wing.metallic = metallic * params[0] / 255;
                        wing.roughness = roughness * params[1] / 255;
                        wing.occlusion = params[2] / 255.0f;
                        if (wing.texture.isNull() || wing.opacity.size() != wing.texture.size())
                            return false;
                        meshes.insert(key, wing);
                    }
                    instance.wings.append(meshes.value(key));
                }
            }
            const int index = instance.rig.size();
            instance.rig.append(std::move(bone));
            if (!readChildren(group(object, "children"), index, instance))
                return false;
        }
        return true;
    }
};
}

bool readHeadMeshes(const QJsonArray &objects, const QHash<QString, QJsonArray> &assets, QByteArrayView tail,
    const ArchiveRead &read, QList<HeadMeshInstance> &instances)
{
    RigReader loader { assets, tail, read, { } };
    if (!loader.visit(objects, -1, instances))
        return false;
    if (!instances.isEmpty()) {
        const auto lighting = loader.rootLighting(objects);
        for (auto &instance : instances)
            instance.lighting = lighting;
    }
    return true;
}
