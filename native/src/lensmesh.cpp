#include "lensmesh.h"

#include "sceneaccess.h"
#include "scenerecords.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QtEndian>
#include <cmath>

using namespace scene;

std::shared_ptr<GpuMesh3D> readLensMesh(const QByteArray &data, QString &error, LensMeshSkin *skin)
{
    const QJsonObject tree = decodeSceneRecords(data, error);
    const QJsonArray records = tree.value("records").toArray();
    if (records.isEmpty()) {
        error = QStringLiteral("The mesh file is not readable: %1").arg(error);
        return nullptr;
    }
    const auto fail = [&](const char *what) {
        error = QStringLiteral("Mesh: %1.").arg(what);
        return nullptr;
    };
    if (field(records, "indexType").value("value").toInt(-1) != 1 || field(records, "topology").value("value").toInt(-1) != 0)
        return fail("only 16-bit triangle lists are supported");
    const auto skinBones = group(records, "skinbones");
    if (!skinBones.isEmpty() && !skin)
        return fail("skinned meshes are not supported");
    const auto layout = group(records, "vertexlayout");
    const int stride = field(layout, "vertexSize").value("value").toInt(0);
    // Offsets of the float attributes this layout uses; -1 when absent.
    int position = -1, normal = -1, tangent = -1, tangentSize = 0, texture0 = -1, texture1 = -1, boneData = -1;
    int color = -1; // four unsigned bytes, 0 to 255 for 0 to 1
    for (const auto &entry : group(layout, "attributes")) {
        const auto attribute = entry.toObject().value("children").toArray();
        if (value(attribute, "semantic") == "color" && field(attribute, "type").value("value").toInt(-1) == 2 &&
            field(attribute, "componentCount").value("value").toInt(0) == 4 && field(attribute, "normalized").value("value").toBool(false)) {
            const int offset = field(attribute, "offset").value("value").toInt(-1);
            if (offset >= 0 && offset + 4 <= stride)
                color = offset;
            continue;
        }
        if (field(attribute, "type").value("value").toInt(-1) != 5)
            continue;
        const QString semantic = value(attribute, "semantic");
        const int offset = field(attribute, "offset").value("value").toInt(-1);
        const int count = field(attribute, "componentCount").value("value").toInt(0);
        if (offset < 0 || offset + count * 4 > stride)
            return fail("an attribute lies outside its vertex");
        if (semantic == "position" && count == 3)
            position = offset;
        else if (semantic == "normal" && count == 3)
            normal = offset;
        else if (semantic == "tangent" && (count == 3 || count == 4))
            tangent = offset, tangentSize = count;
        else if (semantic == "texture0" && count == 2)
            texture0 = offset;
        else if (semantic == "texture1" && count == 2)
            texture1 = offset;
        else if (semantic == "boneData" && count == 4)
            boneData = offset;
    }
    if (stride < 12 || position < 0)
        return fail("no float positions");
    const QByteArray tail = data.mid(tree.value("recordEnd").toInteger());
    const QJsonObject vertices = field(records, "vertices"), indices = field(records, "indices");
    const qint64 vertexBytes = vertices.value("count").toInteger(-1), vertexStart = vertices.value("tailOffset").toInteger(-1);
    const qint64 indexBytes = indices.value("count").toInteger(-1), indexStart = indices.value("tailOffset").toInteger(-1);
    if (vertexBytes <= 0 || vertexStart < 0 || vertexBytes % stride || vertexStart + vertexBytes > tail.size() || indexBytes <= 0 ||
        indexStart < 0 || indexBytes % 6 || indexStart + indexBytes > tail.size())
        return fail(QStringLiteral("vertex or index data out of bounds (%1 vertex bytes at %2, stride %3, %4 index bytes at %5, %6 bytes of data)")
                        .arg(vertexBytes).arg(vertexStart).arg(stride).arg(indexBytes).arg(indexStart).arg(tail.size()).toUtf8().constData());
    auto mesh = std::make_shared<GpuMesh3D>();
    // A file may hold more vertices than its 16-bit indices can name (Lens 57914920888: 72,436). Only
    // those the indices reach are taken.
    qint64 reached = 0;
    for (qint64 i = 0; i < indexBytes; i += 2)
        reached = std::max<qint64>(reached, qFromLittleEndian<quint16>(tail.constData() + indexStart + i) + 1);
    const qint64 count = std::min(vertexBytes / stride, vertexBytes / stride > 65536 ? reached : vertexBytes / stride);
    mesh->vertices.reserve(count * 15);
    for (qint64 i = 0; i < count; ++i) {
        const char *vertex = tail.constData() + vertexStart + i * stride;
        const auto read = [&](int offset, int index, float fallback) {
            return offset < 0 ? fallback : qFromLittleEndian<float>(vertex + offset + index * 4);
        };
        const float values[15] = {read(position, 0, 0), read(position, 1, 0), read(position, 2, 0), 1,
                                  read(normal, 0, 0), read(normal, 1, 0), read(normal, 2, 1),
                                  read(tangent, 0, 1), read(tangent, 1, 0), read(tangent, 2, 0), tangentSize == 4 ? read(tangent, 3, 1) : 1,
                                  read(texture0, 0, 0), read(texture0, 1, 0),
                                  read(texture1 < 0 ? texture0 : texture1, 0, 0), read(texture1 < 0 ? texture0 : texture1, 1, 0)};
        for (int k = 0; k < 15; ++k) {
            // Some files hold NaN in attributes their material never reads.
            if (!std::isfinite(values[k]) && k < 3)
                return fail("a vertex position is not a number");
            mesh->vertices.append(std::isfinite(values[k]) ? values[k] : 0.0f);
        }
        if (color >= 0)
            for (int k = 0; k < 4; ++k)
                mesh->colors.append(quint8(vertex[color + k]) / 255.0f);
    }
    mesh->indices.reserve(indexBytes / 2);
    for (qint64 i = 0; i < indexBytes; i += 2) {
        const quint16 index = qFromLittleEndian<quint16>(tail.constData() + indexStart + i);
        if (index >= count)
            return fail("an index names a missing vertex");
        mesh->indices.append(index);
    }
    if (!skinBones.isEmpty()) {
        if (boneData < 0)
            return fail("a skinned mesh without bone weights");
        *skin = {};
        for (const auto &entry : skinBones) {
            const auto bone = entry.toObject().value("children").toArray();
            const auto stored = field(bone, "invtm").value("value").toArray();
            if (stored.size() != 16)
                return fail("a bone without its bind matrix");
            QMatrix4x4 inverse;
            for (int n = 0; n < 16; ++n)
                inverse(n % 4, n / 4) = float(stored[n].toDouble());
            skin->bones.append(value(bone, "boneName"));
            skin->inverseBind.append(inverse);
        }
        // Weights name bones through a table per index range (render group).
        skin->packed = QList<float>(count * 4, -1.0f);
        const auto groups = group(records, "rgroups");
        for (const auto &entry : groups) {
            const auto range = entry.toObject().value("children").toArray();
            QList<int> remap;
            for (const auto &item : group(range, "bonesremaping"))
                remap.append(field(item.toObject().value("children").toArray(), "boneIndex").value("value").toInt(-1));
            // Older files give the group's index range directly; newer ones as a list of
            // segments ("indexSegment"), each with its own offset and count.
            QList<std::pair<qint64, qint64>> ranges;
            const auto segments = group(range, "indexSegment");
            if (segments.isEmpty()) {
                ranges.append({field(range, "indexOffset").value("value").toInteger(0), field(range, "indexCount").value("value").toInteger(0)});
            } else {
                for (const auto &segmentEntry : segments) {
                    const auto segment = segmentEntry.toObject().value("children").toArray();
                    ranges.append({field(segment, "indexOffset").value("value").toInteger(0), field(segment, "indexCount").value("value").toInteger(0)});
                }
            }
            for (const auto &[first, length] : std::as_const(ranges)) {
            if (first < 0 || length < 0 || first + length > mesh->indices.size())
                return fail("a render group outside the indices");
            for (qint64 i = first; i < first + length; ++i) {
                const quint16 vertex = mesh->indices[i];
                if (skin->packed[vertex * 4] >= 0)
                    continue; // already taken by an earlier group
                const char *stored = tail.constData() + vertexStart + qint64(vertex) * stride + boneData;
                for (int k = 0; k < 4; ++k) {
                    const float value = qFromLittleEndian<float>(stored + k * 4);
                    const int slot = int(value);
                    if (!std::isfinite(value) || value < 0 || slot >= remap.size() || remap[slot] < 0 || remap[slot] >= skin->bones.size())
                        return fail("a vertex names a bone the mesh does not have");
                    skin->packed[vertex * 4 + k] = float(remap[slot]) + (value - float(slot));
                }
            }
            }
        }
        // Vertices no triangle uses keep no weights; they are never drawn.
        for (float &value : skin->packed)
            value = std::max(value, 0.0f);
    }
    return mesh;
}

GpuMesh3D skinLensMesh(const GpuMesh3D &rest, const LensMeshSkin &skin, const QList<QMatrix4x4> &boneMatrices)
{
    GpuMesh3D out = rest;
    const qsizetype count = rest.vertices.size() / 15;
    if (skin.packed.size() != count * 4 || boneMatrices.size() != skin.inverseBind.size())
        return out;
    QList<QMatrix4x4> palette;
    for (qsizetype i = 0; i < boneMatrices.size(); ++i)
        palette.append(boneMatrices[i] * skin.inverseBind[i]);
    for (qsizetype v = 0; v < count; ++v) {
        const float *from = rest.vertices.constData() + v * 15;
        const QVector3D position(from[0], from[1], from[2]), normal(from[4], from[5], from[6]), tangent(from[7], from[8], from[9]);
        QVector3D movedPosition, movedNormal, movedTangent;
        float total = 0;
        for (int k = 0; k < 4; ++k) {
            const float packed = skin.packed[v * 4 + k];
            const int bone = int(packed);
            const float weight = packed - float(bone);
            if (weight <= 0 || bone >= palette.size())
                continue;
            movedPosition += palette[bone].map(position) * weight;
            movedNormal += palette[bone].mapVector(normal) * weight;
            movedTangent += palette[bone].mapVector(tangent) * weight;
            total += weight;
        }
        if (total <= 0)
            continue; // no bones: the vertex stays in its rest pose
        float *to = out.vertices.data() + v * 15;
        movedPosition /= total;
        movedNormal.normalize();
        movedTangent.normalize();
        to[0] = movedPosition.x(), to[1] = movedPosition.y(), to[2] = movedPosition.z();
        to[4] = movedNormal.x(), to[5] = movedNormal.y(), to[6] = movedNormal.z();
        to[7] = movedTangent.x(), to[8] = movedTangent.y(), to[9] = movedTangent.z();
    }
    return out;
}
