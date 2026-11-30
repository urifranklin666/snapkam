#include "headmesh.h"
#include "headpose.h"
#include "winglighting.h"
#include <QPolygonF>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
QQuaternion orientation(const RigBone &bone, float time)
{
    const auto &keys = bone.rotations;
    if (keys.isEmpty())
        return bone.rotation;
    const auto next = std::upper_bound(
        keys.begin(), keys.end(), time, [](float t, const RotationKey &key) { return t < key.time; });
    if (next == keys.begin())
        return keys.first().rotation;
    if (next == keys.end())
        return keys.last().rotation;
    const auto &previous = *(next - 1);
    return QQuaternion::slerp(
        previous.rotation, next->rotation, (time - previous.time) / (next->time - previous.time));
}

float edge(const QVector3D &a, const QVector3D &b, float x, float y)
{
    return (b.x() - a.x()) * (y - a.y()) - (b.y() - a.y()) * (x - a.x());
}

struct ShadowPlane {
    QVector3D origin, normal, direction;
    QPoint offset;

    QVector3D cast(QVector3D p) const
    {
        const float distance
            = QVector3D::dotProduct(origin - p, normal) / QVector3D::dotProduct(direction, normal);
        return p + direction * distance;
    }
};

void drawWing(QImage &frame, QList<float> &depth, const WingMesh &wing, const QList<QMatrix4x4> &pose,
    const HeadPose &projection, const HeadLighting &lighting, const ShadowPlane *shadow = nullptr)
{
    QList<QMatrix4x4> palette;
    for (int i = 0; i < wing.binds.size(); ++i)
        palette.append(pose[wing.rigIndices[i]] * wing.binds[i].inverseBind);
    QList<QVector3D> vertices, normals;
    normals.reserve(wing.vertices.size());
    vertices.reserve(wing.vertices.size());
    for (const auto &v : wing.vertices) {
        QVector3D position, normal;
        float total = 0;
        for (float packed : v.packedBones) {
            const int index = int(packed);
            const float weight = packed - index;
            position += weight * palette[index].map(v.position);
            normal += weight * palette[index].mapVector(v.normal);
            total += weight;
        }
        normals.append(projection.rotation.rotatedVector(normal.normalized()));
        position /= std::max(total, 1e-6f);
        if (shadow) {
            auto p = projection.project(shadow->cast(position));
            p -= QVector3D(shadow->offset);
            vertices.append(p);
        } else {
            vertices.append(projection.project(position));
        }
    }
    for (int i = 0; i < wing.indices.size(); i += 3) {
        const int i0 = wing.indices[i], i1 = wing.indices[i + 1], i2 = wing.indices[i + 2];
        const auto &a = vertices[i0], &b = vertices[i1], &c = vertices[i2];
        const float area = edge(a, b, c.x(), c.y());
        if (a.z() <= 0 || b.z() <= 0 || c.z() <= 0 || !std::isfinite(area) || std::abs(area) < 0.001f)
            continue;
        const auto xBound = [&](float x) { return int(std::clamp(x, 0.0f, float(frame.width() - 1))); };
        const auto yBound = [&](float y) { return int(std::clamp(y, 0.0f, float(frame.height() - 1))); };
        const int left = xBound(std::min({ a.x(), b.x(), c.x() })),
                  right = xBound(std::max({ a.x(), b.x(), c.x() }) + 1);
        const int top = yBound(std::min({ a.y(), b.y(), c.y() })),
                  bottom = yBound(std::max({ a.y(), b.y(), c.y() }) + 1);
        for (int y = top; y <= bottom; ++y) {
            auto *row = frame.scanLine(y);
            for (int x = left; x <= right; ++x) {
                float wa = edge(b, c, x + 0.5f, y + 0.5f) / area, wb = edge(c, a, x + 0.5f, y + 0.5f) / area,
                      wc = 1 - wa - wb;
                if (std::min({ wa, wb, wc }) < 0)
                    continue;
                const float z = wa * a.z() + wb * b.z() + wc * c.z();
                const int index = y * frame.width() + x;
                if (!shadow && z < depth[index])
                    continue;
                wa *= a.z() / z;
                wb *= b.z() / z;
                wc *= c.z() / z;
                const QPointF uv
                    = wa * wing.vertices[i0].uv + wb * wing.vertices[i1].uv + wc * wing.vertices[i2].uv;
                const double tx
                    = std::clamp(uv.x() * wing.texture.width() - 0.5, 0.0, double(wing.texture.width() - 1));
                const double ty = std::clamp(
                    (1 - uv.y()) * wing.texture.height() - 0.5, 0.0, double(wing.texture.height() - 1));
                const int x0 = int(tx), y0 = int(ty);
                const int x1 = std::min(x0 + 1, wing.texture.width() - 1),
                          y1 = std::min(y0 + 1, wing.texture.height() - 1);
                const auto sample = [&](const QImage &image, int channel) {
                    const auto *top = image.constScanLine(y0), *bottom = image.constScanLine(y1);
                    const double dx = tx - x0, dy = ty - y0;
                    return (1 - dy) * ((1 - dx) * top[4 * x0 + channel] + dx * top[4 * x1 + channel])
                        + dy * ((1 - dx) * bottom[4 * x0 + channel] + dx * bottom[4 * x1 + channel]);
                };
                const double alpha = sample(wing.opacity, 0) / 255.0;
                if (alpha < 1.0 / 255)
                    continue;
                if (shadow) {
                    row[x] = std::max(row[x], uchar(std::lround(255 * alpha)));
                    continue;
                }
                depth[index] = z;
                const QVector3D base(sample(wing.texture, 0) / 255, sample(wing.texture, 1) / 255,
                    sample(wing.texture, 2) / 255);
                const auto lit = shadeWing(base, wa * normals[i0] + wb * normals[i1] + wc * normals[i2],
                    projection.viewDirection(x + 0.5f, y + 0.5f), wing, lighting);
                for (int channel = 0; channel < 3; ++channel) {
                    auto &out = row[4 * x + channel];
                    out = std::lround(out + alpha * (255 * lit[channel] - out));
                }
            }
        }
    }
}

QImage blurShadow(const QImage &mask, float sigma)
{
    if (sigma < 0.35f)
        return mask;
    const int radius = std::min(12, int(std::ceil(3 * sigma)));
    QList<float> weights(2 * radius + 1);
    float sum = 0;
    for (int i = -radius; i <= radius; ++i) {
        weights[i + radius] = std::exp(-0.5f * i * i / (sigma * sigma));
        sum += weights[i + radius];
    }
    for (auto &w : weights)
        w /= sum;
    QImage input = mask;
    for (bool horizontal : { true, false }) {
        QImage output(input.size(), QImage::Format_Grayscale8);
        for (int y = 0; y < mask.height(); ++y) {
            auto *row = output.scanLine(y);
            for (int x = 0; x < mask.width(); ++x) {
                float v = 0;
                for (int t = -radius; t <= radius; ++t) {
                    int sx = horizontal ? x + t : x, sy = horizontal ? y : y + t;
                    if (sx >= 0 && sx < mask.width() && sy >= 0 && sy < mask.height())
                        v += weights[t + radius] * input.constScanLine(sy)[sx];
                }
                row[x] = std::lround(v);
            }
        }
        input = output;
    }
    return input;
}

void drawShadow(QImage &frame, const HeadMeshInstance &instance, const QList<QMatrix4x4> &pose,
    const HeadPose &projection)
{
    const auto &light = instance.lighting;
    if (instance.receiverBone < 0 || light.shadowDensity <= 0 || light.shadowTextureSize <= 0)
        return;
    const auto &receiver = pose[instance.receiverBone];
    ShadowPlane plane { receiver.map(QVector3D { }), receiver.mapVector({ 0, 1, 0 }).normalized(),
        projection.rotation.conjugated().rotatedVector(-light.lightDirection), { } };
    if (std::abs(QVector3D::dotProduct(plane.normal, plane.direction)) < 0.001f)
        return;
    const auto &r = instance.receiverXZ;
    QPolygonF polygon;
    for (const auto &corner : { r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft() })
        polygon.append(projection.project(receiver.map(QVector3D(corner.x(), 0, corner.y()))).toPointF());
    const auto bounds = polygon.boundingRect().toAlignedRect().intersected(frame.rect());
    if (bounds.isEmpty())
        return;
    plane.offset = bounds.topLeft();
    QImage mask(bounds.size(), QImage::Format_Grayscale8);
    mask.fill(0);
    QList<float> unusedDepth;
    for (const auto &wing : instance.wings)
        drawWing(mask, unusedDepth, wing, pose, projection, light, &plane);
    const float sigma
        = light.shadowBlurRadius * std::max(bounds.width(), bounds.height()) / light.shadowTextureSize;
    mask = blurShadow(mask, sigma);
    for (int y = 0; y < mask.height(); ++y) {
        auto *out = frame.scanLine(y + bounds.y()) + 4 * bounds.x();
        const auto *coverage = mask.constScanLine(y);
        for (int x = 0; x < mask.width(); ++x, out += 4) {
            if (!coverage[x]
                || !polygon.containsPoint(
                    QPointF(bounds.x() + x + 0.5, bounds.y() + y + 0.5), Qt::OddEvenFill))
                continue;
            const float opacity = coverage[x] / 255.f * light.shadowDensity;
            for (int c = 0; c < 3; ++c)
                out[c] = std::lround(out[c] * (1 - opacity * (1 - light.shadowColor[c])));
        }
    }
}

}

void drawHeadMeshes(QImage &frame, const QList<FacePoints> &faces, const QList<HeadMeshInstance> &instances,
    double elapsedSeconds)
{
    if (faces.isEmpty() || instances.isEmpty() || frame.format() != QImage::Format_RGBA8888)
        return;
    QList<float> depth(frame.width() * frame.height(), -std::numeric_limits<float>::infinity());
    struct Draw {
        const HeadMeshInstance *instance;
        HeadPose projection;
        QList<QMatrix4x4> pose;
    };
    QList<Draw> draws;
    QList<std::optional<HeadPose>> projections;
    for (const auto &face : faces)
        projections.append(estimateHeadPose(face, frame.size()));
    for (const auto &instance : instances) {
        if (instance.faceIndex < 0 || instance.faceIndex >= faces.size())
            continue;
        if (!projections[instance.faceIndex])
            continue;
        const auto &projection = *projections[instance.faceIndex];
        const float time
            = std::fmod(elapsedSeconds * instance.speed + instance.offsetSeconds, instance.duration);
        QList<QMatrix4x4> pose;
        for (const auto &bone : instance.rig) {
            auto transform = bone.parent < 0 ? instance.local : pose[bone.parent];
            transform.translate(bone.translation);
            transform.rotate(orientation(bone, time));
            transform.scale(bone.scale);
            pose.append(transform);
        }
        drawShadow(frame, instance, pose, projection);
        draws.append({ &instance, projection, std::move(pose) });
    }
    for (const auto &draw : draws) {
        for (const auto &wing : draw.instance->wings)
            drawWing(frame, depth, wing, draw.pose, draw.projection, draw.instance->lighting);
    }
}
