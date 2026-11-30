#include "eyemesh.h"
#include "sceneaccess.h"
#include "scenerecords.h"

#include <QCryptographicHash>
#include <QBuffer>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
using namespace scene;

int number(const QJsonArray &data, const QString &name)
{
    return field(data, name).value("value").toInt(-1);
}

bool enabled(const QJsonArray &data, const QString &name)
{
    return field(data, name).value("value").toBool(true);
}

float readFloat(const char *p)
{
    const auto bits = qFromLittleEndian<quint32>(p);
    float result;
    std::memcpy(&result, &bits, sizeof result);
    return result;
}

bool loadMesh(const QByteArray &bytes, EyeMesh &eye)
{
    QString error;
    const auto tree = decodeSceneRecords(bytes, error);
    if (tree.isEmpty())
        return false;
    const auto records = tree.value("records").toArray();
    const auto layout = group(records, "vertexlayout");
    if (number(layout, "vertexSize") != 48 || number(records, "indexType") != 1 ||
        number(records, "topology") != 0)
        return false;
    const auto attributes = group(layout, "attributes");
    if (attributes.isEmpty())
        return false;
    const auto position = attributes.first().toObject().value("children").toArray();
    if (value(position, "semantic") != "position" || number(position, "offset") != 0 ||
        number(position, "type") != 5 || number(position, "componentCount") != 3)
        return false;

    const QByteArrayView tail = QByteArrayView(bytes).sliced(tree.value("recordEnd").toInteger());
    const auto section = [&](const QString &name, int stride) {
        const auto record = field(records, name);
        const auto offset = record.value("tailOffset").toInteger(-1);
        const auto size = record.value("count").toInteger(-1);
        if (offset < 0 || offset > tail.size() || size <= 0 || size > tail.size() - offset || size % stride)
            return QByteArrayView();
        return tail.sliced(offset, size);
    };
    const auto vertices = section("vertices", 48);
    const auto indices = section("indices", 6);
    if (vertices.isEmpty() || indices.isEmpty() || indices.size() > 65536)
        return false;
    for (qsizetype i = 0; i < vertices.size(); i += 48) {
        const auto *p = vertices.data() + i;
        const QVector3D v(readFloat(p), readFloat(p + 4), readFloat(p + 8));
        if (!std::isfinite(v.lengthSquared()) || v.lengthSquared() > 16)
            return false;
        eye.vertices.append(v);
    }
    for (qsizetype i = 0; i < indices.size(); i += 2) {
        const auto index = qFromLittleEndian<quint16>(indices.data() + i);
        if (index >= eye.vertices.size())
            return false;
        eye.indices.append(index);
    }
    return true;
}

bool loadMaterial(const QJsonArray &material, const ArchiveRead &read, EyeMesh &eye)
{
    const auto passes = group(material, "passes");
    if (passes.size() != 1)
        return false;
    const auto pass = passes.first().toObject().value("children").toArray();
    const auto shader = filePath(group(pass, "provider"));
    if (!shader.startsWith("Files/") ||
        QCryptographicHash::hash(read(shader.toUtf8(), 256 * 1024), QCryptographicHash::Sha256).toHex()
            != "51c3dca65c94627cd0448fdc039c7875d58e6150c20f0c4d9ae9ebe2a05fd73d")
        return false;
    QHash<QString, QJsonValue> props;
    for (const auto &entry : group(pass, "properties")) {
        const auto property = entry.toObject().value("children").toArray();
        props.insert(value(property, "name"), field(property, "value").value("value"));
    }
    const auto color = [&](const QString &name, QVector3D &target) {
        const auto values = props.value(name).toArray();
        if (values.size() != 3)
            return false;
        for (int c = 0; c < 3; ++c) {
            const double n = values[c].toDouble(-1);
            if (!(n >= 0 && n <= 1))
                return false;
            target[c] = n;
        }
        return true;
    };
    eye.irisScale = props.value("irisScale").toDouble(-1);
    eye.pupilScale = props.value("pupilScale").toDouble(-1);
    return eye.irisScale > 0 && eye.irisScale <= 1 && eye.pupilScale > 0 && eye.pupilScale <= 1 &&
        color("irisInnerColor", eye.innerColor) && color("irisOuterColor", eye.outerColor) &&
        color("pupilColor", eye.pupilColor);
}

void loadProjection(const QJsonArray &component, const QJsonArray &provider,
    const QHash<QString, QJsonArray> &assets, const ArchiveRead &read, int face,
    QList<FaceProjection> &projections)
{
    if (value(provider, "type") != "Provider.FaceRenderObjectProvider" ||
        number(provider, "faceIndex") != face || number(provider, "faceMeshVersion") != 3)
        return;
    for (const auto &entry : group(component, "materials")) {
        const auto slot = entry.toObject().value("children").toArray();
        const auto material = assets.value(value(group(slot, "material"), "uid"));
        const auto passes = group(material, "passes");
        if (passes.size() != 1)
            continue;
        const auto pass = passes.first().toObject().value("children").toArray();
        const auto shader = filePath(group(pass, "provider"));
        if (!shader.startsWith("Files/") || QCryptographicHash::hash(read(shader.toUtf8(), 256 * 1024),
            QCryptographicHash::Sha256).toHex() != "58c305afeee24908518977abeba4cf95673486deacfa5345e58b53d756e78db1")
            continue;
        QString textureUid;
        double opacity = -1;
        for (const auto &propEntry : group(pass, "properties")) {
            const auto prop = propEntry.toObject().value("children").toArray();
            const auto name = value(prop, "name");
            if (name == "baseTex")
                textureUid = value(group(prop, "value"), "uid");
            if (name == "baseColor")
                opacity = field(prop, "value").value("value").toArray().at(3).toDouble(-1);
        }
        const auto path = filePath(group(assets.value(textureUid), "provider"));
        if (!(opacity > 0 && opacity <= 1) || !path.startsWith("Files/"))
            continue;
        auto bytes = read(path.toUtf8(), 512 * 1024);
        const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
        const bool mouth = digest == "b1f2af8157b7a3c9d7c95d952ab6b4a7b13346b210aeac87af92a127f31cf2e7";
        if (!mouth && digest != "0b5464a105d02cd89703a9a65029c3b9a01f1118444382b5ff1cb4d82b6f1a29")
            continue;
        QBuffer buffer(&bytes);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer, "png");
        const auto image = reader.read();
        if (image.size() == QSize(1024, 1024))
            projections.append({mouth ? FaceProjection::Kind::Mouth : FaceProjection::Kind::Eyeshadow,
                face, number(component, "renderorder"), opacity, image});
    }
}

void collect(const QJsonArray &objects, const QHash<QString, QJsonArray> &assets, const ArchiveRead &read,
    QList<EyeMesh> &eyes, QList<FaceProjection> &projections, int faceIndex = -1, int corner = -1)
{
    for (const auto &entry : objects) {
        const auto object = entry.toObject().value("children").toArray();
        if (!enabled(object, "isuserenabled"))
            continue;
        int face = faceIndex, eyeCorner = corner;
        for (const auto &record : group(object, "components")) {
            const auto component = record.toObject().value("children").toArray();
            if (!enabled(component, "isenabled"))
                continue;
            const auto type = value(component, "type");
            if (type == "Component.Head") {
                face = number(component, "faceIndex");
                const int attachment = number(component, "attachmentPointType");
                eyeCorner = attachment == 4 ? 36 : attachment == 5 ? 42 : -1;
            }
            if (type != "Component.RenderMeshVisual" || face < 0 || face > 1)
                continue;
            const auto mesh = assets.value(value(group(component, "mesh"), "uid"));
            const auto provider = group(mesh, "provider");
            if (eyeCorner < 0) {
                loadProjection(component, provider, assets, read, face, projections);
                continue;
            }
            const auto materials = group(component, "materials");
            if (materials.size() != 1)
                continue;
            const auto slot = materials.first().toObject().value("children").toArray();
            const auto material = assets.value(value(group(slot, "material"), "uid"));
            EyeMesh eye{};
            eye.faceIndex = face;
            eye.corner = eyeCorner;
            eye.order = number(component, "renderorder");
            if (eye.order >= 0 && value(provider, "type") == "Provider.FileRenderObjectProvider" &&
                loadMaterial(material, read, eye) && loadMesh(read(filePath(provider).toUtf8(), 256 * 1024), eye))
                eyes.append(std::move(eye));
        }
        collect(group(object, "children"), assets, read, eyes, projections, face, eyeCorner);
    }
}
}

QList<EyeMesh> readEyeMeshes(const QJsonArray &objects, const QHash<QString, QJsonArray> &assets,
    const ArchiveRead &read, QList<FaceProjection> &projections)
{
    QList<EyeMesh> result;
    collect(objects, assets, read, result, projections);
    std::stable_sort(result.begin(), result.end(), [](const auto &a, const auto &b) { return a.order < b.order; });
    std::stable_sort(projections.begin(), projections.end(), [](const auto &a, const auto &b) { return a.order < b.order; });
    return result;
}

void drawFaceProjection(QImage &frame, const FacePoints &face, const QList<Triangle> &triangles,
    const FaceProjection &projection)
{
    const bool mouth = projection.kind == FaceProjection::Kind::Mouth;
    const QPointF left = mouth ? face[48] : (face[36] + face[39]) * .5;
    const QPointF right = mouth ? face[54] : (face[42] + face[45]) * .5;
    if (QLineF(left, right).length() < 2)
        return;
    // Match the atlas anchors to the tracked lip corners or eye centers.
    const QPointF atlasCenter = mouth ? QPointF(521, 674) : QPointF(506, 344);
    const QPointF xAxis = (right - left) / (mouth ? 760. : 294.);
    const QPointF yAxis(-xAxis.y(), xAxis.x());
    const QPointF origin = (left + right) * .5 - xAxis * atlasCenter.x() - yAxis * atlasCenter.y();
    const QTransform transform(xAxis.x(), xAxis.y(), yAxis.x(), yAxis.y(), origin.x(), origin.y());
    QPainterPath clip;
    clip.setFillRule(Qt::WindingFill);
    for (const auto &[i, j, k] : triangles) {
        const auto a = face[i], b = face[j], c = face[k];
        const auto ab = b - a, ac = c - a;
        const bool forward = ab.x() * ac.y() >= ab.y() * ac.x();
        clip.addPolygon(QPolygonF({a, forward ? b : c, forward ? c : b, a}));
    }
    const auto cutout = [&](int first, int count) {
        QPolygonF contour;
        for (int i = 0; i < count; ++i)
            contour.append(face[first + i]);
        QPainterPath hole;
        hole.addPolygon(contour);
        hole.closeSubpath();
        clip = clip.subtracted(hole);
    };
    if (mouth) {
        cutout(60, 8);
    } else {
        cutout(36, 6);
        cutout(42, 6);
    }
    QPainter painter(&frame);
    painter.setClipPath(clip);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.setOpacity(projection.opacity);
    painter.setWorldTransform(transform);
    painter.drawImage(QPointF(), projection.texture);
}

void drawEyeMesh(QImage &frame, const FacePoints &face, const EyeMesh &eye)
{
    if (frame.format() != QImage::Format_RGBA8888)
        return;
    QPolygonF lid;
    for (int i = 0; i < 6; ++i)
        lid.append(face[eye.corner + i]);
    const QPointF axis = (lid[3] - lid[0]) * .5;
    const QPointF perpendicular(-axis.y(), axis.x());
    const QPointF center = (lid[0] + lid[3]) * .5;
    const auto region = lid.boundingRect().toAlignedRect().intersected(frame.rect());
    if (region.isEmpty() || QPointF::dotProduct(axis, axis) < 1)
        return;
    QList<QPointF> projected;
    for (const auto &v : eye.vertices)
        projected.append(center + (axis * v.x() - perpendicular * v.y()) / 1.56);
    QList<float> depth(region.width() * region.height(), -10.f);
    const auto cross = [](QPointF a, QPointF b) { return a.x() * b.y() - a.y() * b.x(); };
    for (qsizetype i = 0; i < eye.indices.size(); i += 3) {
        const int ia = eye.indices[i], ib = eye.indices[i + 1], ic = eye.indices[i + 2];
        const auto a = projected[ia], b = projected[ib], c = projected[ic];
        const double area = cross(b - a, c - a);
        if (std::abs(area) < 1e-6)
            continue;
        const auto bounds = QPolygonF({a, b, c}).boundingRect().toAlignedRect().intersected(region);
        for (int y = bounds.top(); y <= bounds.bottom(); ++y) {
            auto *row = frame.scanLine(y);
            for (int x = bounds.left(); x <= bounds.right(); ++x) {
                const QPointF p(x + .5, y + .5);
                const double v = cross(p - a, c - a) / area;
                const double w = cross(b - a, p - a) / area;
                if (v < 0 || w < 0 || v + w > 1 || !lid.containsPoint(p, Qt::OddEvenFill))
                    continue;
                const auto position = (1 - v - w) * eye.vertices[ia] + v * eye.vertices[ib] + w * eye.vertices[ic];
                auto &nearest = depth[(y - region.top()) * region.width() + x - region.left()];
                if (position.z() <= nearest)
                    continue;
                nearest = position.z();
                const double radius = std::hypot(position.x(), position.y()) / 1.56;
                const double iris = eye.irisScale * .66;
                const double pupil = iris * eye.pupilScale * .45;
                const double shade = .72 + .28 * std::max(0.f, position.z() / 1.56f);
                QVector3D color(shade, shade, shade);
                if (radius < pupil) {
                    color = eye.pupilColor * shade;
                } else if (radius < iris) {
                    const float mix = (radius - pupil) / (iris - pupil);
                    color = shade * ((1 - mix) * eye.innerColor + mix * eye.outerColor);
                }
                for (int channel = 0; channel < 3; ++channel)
                    row[4 * x + channel] = std::lround(std::clamp(color[channel], 0.f, 1.f) * 255);
            }
        }
    }
}
