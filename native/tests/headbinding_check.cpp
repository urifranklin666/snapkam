// Study check for head-bound 3D objects, not part of bin/test: it needs the
// dlib landmark model, a Lens archive and a picture with a face.
//
//   headbinding-check MODEL.dat LENS.asset PICTURE.png OUT.png
//
// Every mesh under a Head component is placed with the head pose
// (estimateHeadPose) and drawn flat over the picture, so its placement can be
// compared with a capture of the original client. No shading, no depth.
#include "facetracker.h"
#include "headpose.h"
#include "lensarchive.h"
#include "sceneaccess.h"
#include "scenerecords.h"

#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QMatrix4x4>
#include <QPainter>
#include <QtEndian>
#include <cstdio>
#include <cstring>

using namespace scene;

static QMatrix4x4 localMatrix(const QJsonArray &object)
{
    const auto numbers = [&](const char *name, int count) {
        const QJsonArray array = field(object, name).value("value").toArray();
        QList<float> out;
        for (int i = 0; i < count; ++i)
            out.append(float(array.at(i).toDouble(i == 3 ? 1 : 0)));
        return out;
    };
    const auto p = numbers("position", 3), r = numbers("rotation", 4), s = numbers("scale", 3);
    QMatrix4x4 matrix;
    matrix.translate(p[0], p[1], p[2]);
    matrix.rotate(QQuaternion(r[3], r[0], r[1], r[2]));
    matrix.scale(s[0], s[1], s[2]);
    return matrix;
}

struct Placed {
    QString name;
    QMatrix4x4 toHead;
    QString meshUid;
};

static void collect(const QJsonArray &objects, bool underHead, const QMatrix4x4 &toHead, QList<Placed> &out)
{
    for (const auto &entry : objects) {
        const QJsonArray object = entry.toObject().value("children").toArray();
        bool head = false;
        QString mesh;
        for (const auto &component : group(object, "components")) {
            const QJsonArray fields = component.toObject().value("children").toArray();
            head = head || value(fields, "type") == "Component.Head";
            if (value(fields, "type") == "Component.RenderMeshVisual")
                mesh = value(group(fields, "mesh"), "uid");
        }
        // The Head object's own frame is the head; its descendants are placed in it.
        const QMatrix4x4 here = head ? QMatrix4x4() : underHead ? toHead * localMatrix(object) : QMatrix4x4();
        if (underHead && !mesh.isEmpty())
            out.append({value(object, "name"), here, mesh});
        collect(group(object, "children"), underHead || head, here, out);
    }
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (argc != 5) {
        fprintf(stderr, "usage: headbinding-check MODEL.dat LENS.asset PICTURE.png OUT.png\n");
        return 2;
    }
    QFile archiveFile(argv[2]);
    QImage picture(argv[3]);
    FaceTracker tracker;
    QString error;
    if (!archiveFile.open(QIODevice::ReadOnly) || picture.isNull() || !tracker.load(argv[1], error)) {
        fprintf(stderr, "Could not read the inputs. %s\n", qPrintable(error));
        return 2;
    }
    const QByteArray zip = archiveFile.readAll();
    const QJsonArray records = decodeSceneRecords(archiveMember(zip, "scene.scn", 2 * 1024 * 1024), error).value("records").toArray();
    QHash<QString, QJsonArray> assets;
    for (const auto &entry : group(records, "assets")) {
        const QJsonArray asset = entry.toObject().value("children").toArray();
        assets.insert(value(asset, "uid"), asset);
    }
    QList<Placed> placed;
    collect(group(records, "sceneobjects"), false, {}, placed);
    const auto faces = tracker.locate(picture.convertToFormat(QImage::Format_RGB888));
    if (faces.isEmpty()) {
        fprintf(stderr, "No face in the picture.\n");
        return 2;
    }
    const auto pose = estimateHeadPose(faces[0], picture.size());
    if (!pose) {
        fprintf(stderr, "No head pose.\n");
        return 2;
    }
    const QVector3D euler = pose->rotation.toEulerAngles();
    printf("head pose: translation %.1f %.1f %.1f cm, pitch %.1f yaw %.1f roll %.1f degrees, focal %.1f px\n", pose->translation.x(),
           pose->translation.y(), pose->translation.z(), euler.x(), euler.y(), euler.z(), pose->focal);
    QImage out = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&out);
    painter.setRenderHint(QPainter::Antialiasing);
    int number = 0;
    for (const Placed &item : std::as_const(placed)) {
        const QString path = filePath(group(assets.value(item.meshUid), "provider"));
        const QByteArray data = archiveMember(zip, path.split('/', Qt::SkipEmptyParts).join('/').toUtf8(), 16 * 1024 * 1024);
        const QJsonObject tree = decodeSceneRecords(data, error);
        const QJsonArray mesh = tree.value("records").toArray();
        const int stride = field(group(mesh, "vertexlayout"), "vertexSize").value("value").toInt();
        const QJsonObject vertices = field(mesh, "vertices"), indices = field(mesh, "indices");
        const QByteArray tail = data.mid(tree.value("recordEnd").toInteger());
        const qint64 vertexBytes = vertices.value("count").toInteger(), indexBytes = indices.value("count").toInteger();
        if (mesh.isEmpty() || stride < 12 || vertexBytes <= 0 || vertices.value("tailOffset").toInteger() + vertexBytes > tail.size() ||
            indices.value("tailOffset").toInteger() + indexBytes > tail.size()) {
            printf("%s: mesh %s not read (%s)\n", qPrintable(item.name), qPrintable(path), qPrintable(error));
            continue;
        }
        QList<QPointF> points;
        const char *base = tail.constData() + vertices.value("tailOffset").toInteger();
        QRectF box;
        for (qint64 at = 0; at + stride <= vertexBytes; at += stride) {
            float v[3];
            memcpy(v, base + at, 12);
            const QVector3D screen = pose->project(item.toHead.map(QVector3D(v[0], v[1], v[2])));
            points.append(screen.toPointF());
            box = box.isNull() ? QRectF(screen.toPointF(), QSizeF(0.01, 0.01)) : box.united(QRectF(screen.toPointF(), QSizeF(0.01, 0.01)));
        }
        const char *index = tail.constData() + indices.value("tailOffset").toInteger();
        painter.setPen(Qt::NoPen);
        painter.setBrush(number++ % 2 ? QColor(255, 80, 0, 70) : QColor(0, 220, 255, 120));
        for (qint64 at = 0; at + 6 <= indexBytes; at += 6) {
            const quint16 a = qFromLittleEndian<quint16>(index + at), b = qFromLittleEndian<quint16>(index + at + 2),
                          c = qFromLittleEndian<quint16>(index + at + 4);
            if (a < points.size() && b < points.size() && c < points.size())
                painter.drawPolygon(QPolygonF({points[a], points[b], points[c]}));
        }
        printf("%s: %lld vertices, drawn in %.0f,%.0f %.0fx%.0f\n", qPrintable(item.name), vertexBytes / stride, box.x(), box.y(),
               box.width(), box.height());
    }
    painter.end();
    return out.save(argv[4]) ? 0 : 1;
}
