#include "lensmesh.h"
#include "scenerecords.h"

#include <QtEndian>
#include <cmath>
#include <cstdio>
#include <cstring>

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAILED: %s\n", what);
    }
}

// Writes a version 1 record file: every record carries its name.
struct Writer {
    QByteArray records;
    void header(quint16 tag, const char *name, quint32 size)
    {
        append16(tag);
        append32(quint32(strlen(name)));
        records.append(name);
        append32(size);
    }
    void append16(quint16 value) { records.append(reinterpret_cast<const char *>(&value), 2); }
    void append32(quint32 value) { records.append(reinterpret_cast<const char *>(&value), 4); }
    void number(const char *name, quint32 value)
    {
        header(2, name, 4);
        append32(value);
    }
    void string(const char *name, const char *value)
    {
        header(4, name, quint32(strlen(value)));
        append32(quint32(strlen(value)));
        records.append(value);
    }
    void blob(const char *name, quint32 bytes, quint32 tailOffset)
    {
        header(15, name, bytes);
        append32(tailOffset);
    }
    void open(const char *name) { header(14, name, 0); }
    void close() { append16(0); }
    QByteArray file(const QByteArray &tail)
    {
        QByteArray out(72, '\0');
        const quint32 version = 1, end = quint32(72 + records.size() + 2);
        memcpy(out.data(), &version, 4);
        memcpy(out.data() + 4, &end, 4);
        out.append(records);
        out.append(2, '\0'); // the root's terminator
        return out + tail;
    }
};

// One triangle, 20 bytes per vertex: position and texture0.
static QByteArray triangleFile(quint32 indexType = 1, bool skinned = false, quint16 lastIndex = 2)
{
    Writer w;
    w.number("indexType", indexType);
    w.number("topology", 0);
    w.blob("vertices", 60, 0);
    w.blob("indices", 6, 60);
    w.open("vertexlayout");
    w.number("vertexSize", 20);
    w.open("attributes");
    const auto attribute = [&](const char *semantic, quint32 count, quint32 offset) {
        w.open("");
        w.string("semantic", semantic);
        w.number("type", 5);
        w.number("componentCount", count);
        w.number("offset", offset);
        w.close();
    };
    attribute("texture0", 2, 12);
    attribute("position", 3, 0);
    w.close();
    w.close();
    w.open("skinbones");
    if (skinned) {
        w.open("");
        w.string("boneName", "jaw");
        w.close();
    }
    w.close();
    const float vertices[15] = {0, 0, 0, 0.25f, 0.5f, 1, 0, 0, 1, 0, 0, 2, -3, 0, 1};
    const quint16 indices[3] = {0, 1, lastIndex};
    QByteArray tail(reinterpret_cast<const char *>(vertices), 60);
    tail.append(reinterpret_cast<const char *>(indices), 6);
    return w.file(tail);
}

int main()
{
    QString error;
    // The version 1 record layout itself.
    const QJsonObject tree = decodeSceneRecords(triangleFile(), error);
    check(!tree.isEmpty() && tree.value("records").toArray().size() == 6, "a version 1 record file is decoded");

    const auto mesh = readLensMesh(triangleFile(), error);
    check(mesh && mesh->vertices.size() == 45 && mesh->indices == QList<quint16>({0, 1, 2}), "a triangle is read");
    if (mesh) {
        const float *second = mesh->vertices.constData() + 15, *third = mesh->vertices.constData() + 30;
        check(second[0] == 1 && second[1] == 0 && second[2] == 0 && second[3] == 1, "positions get w = 1");
        check(third[0] == 0 && third[1] == 2 && third[2] == -3, "in the file's order");
        check(second[4] == 0 && second[5] == 0 && second[6] == 1 && second[7] == 1 && second[10] == 1,
              "a missing normal is +z and a missing tangent +x");
        check(mesh->vertices[11] == 0.25f && mesh->vertices[12] == 0.5f && mesh->vertices[13] == 0.25f && mesh->vertices[14] == 0.5f,
              "texture1 falls back to texture0");
    }
    check(!readLensMesh(triangleFile(2), error) && !error.isEmpty(), "32-bit indices are refused");
    check(!readLensMesh(triangleFile(1, true), error), "a skinned mesh is refused");
    check(!readLensMesh(triangleFile(1, false, 7), error), "an index past the vertices is refused");
    QByteArray cut = triangleFile();
    cut.chop(8);
    check(!readLensMesh(cut, error), "truncated data is refused");
    check(!readLensMesh("not a mesh", error), "other bytes are refused");
    // Skinning: two vertices, two bones.
    {
        GpuMesh3D rest;
        rest.vertices = {1, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0, 0,  // at x = 1, normal +z
                         0, 2, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0, 0, 0, 0}; // at y = 2, normal +y
        rest.indices = {0, 1, 0};
        LensMeshSkin skin;
        skin.bones = {"root", "tip"};
        QMatrix4x4 tipBind;
        tipBind.translate(0, -2, 0); // the tip bone rests at y = 2
        skin.inverseBind = {QMatrix4x4(), tipBind};
        // Vertex 0: all on bone 0. Vertex 1: half on each.
        skin.packed = {0.999f, 0, 0, 0, 0.5f, 1.5f, 0, 0};
        QMatrix4x4 root, tip;
        root.translate(10, 0, 0);
        tip.translate(0, 2, 0);
        tip.rotate(90, 0, 0, 1); // the tip bone turns a quarter about z where it rests
        const GpuMesh3D moved = skinLensMesh(rest, skin, {root, tip});
        check(std::abs(moved.vertices[0] - 11) < 1e-4f && std::abs(moved.vertices[1]) < 1e-4f, "a vertex follows its bone");
        // Bone 0 takes vertex 1 to (10, 2, 0); bone 1 leaves it at its own origin, (0, 2, 0).
        check(std::abs(moved.vertices[15] - 5) < 1e-4f && std::abs(moved.vertices[16] - 2) < 1e-4f, "weights mix the bones");
        check(moved.indices == rest.indices && moved.vertices[11] == rest.vertices[11], "indices and texture coordinates are kept");
        const GpuMesh3D same = skinLensMesh(rest, skin, {root});
        check(same.vertices == rest.vertices, "a bone list of the wrong length leaves the rest pose");
        skin.packed = {0, 0, 0, 0, 0, 0, 0, 0};
        check(skinLensMesh(rest, skin, {root, tip}).vertices == rest.vertices, "a vertex without weights stays put");
    }

    if (failures == 0)
        printf("lens mesh tests passed\n");
    return failures ? 1 : 0;
}
