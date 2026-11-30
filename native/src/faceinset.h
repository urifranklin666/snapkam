#pragma once

// A face inset: a part of the face (an eye, the mouth, the nose, the whole
// face) cut out of the camera picture with a soft edge, to be drawn somewhere
// else. The outline and the mesh follow the original client (its mesh builder
// is at 0x140ac19c0, the region tables at 0x140e70b00): the outline points'
// convex hull, closed, becomes a Catmull-Rom curve sampled `subdivided`
// times; the mesh is a fan inside the curve pulled in by `contraction`, fully
// opaque, and a ring from there to the curve pushed out by `expansion`,
// fading to nothing.

#include <QList>
#include <QPointF>
#include <QSize>
#include <algorithm>
#include <cmath>

// Face model (Candide) vertices around a region, in order: 0 the eye on the
// left of the picture, 1 the eye on the right, 2 mouth, 3 nose, 5 the whole
// face. 4 is a region scripts define and has none.
inline QList<int> faceInsetOutline(int region)
{
    switch (region) {
    case 0:
        return {52, 96, 53, 102, 57, 110, 56, 104};
    case 1:
        return {19, 103, 23, 109, 24, 101, 20, 95};
    case 2:
        return {66, 80, 89, 86, 8, 85, 88, 79, 33};
    case 3:
        return {6, 111, 26, 25, 92, 77, 78, 93, 58, 59, 112};
    case 5:
        return {0, 11, 12, 14, 29, 28, 30, 32, 10, 65, 63, 61, 62, 47, 45, 44};
    default:
        return {};
    }
}

struct FaceInsetMesh {
    QPointF centre;         // of the outline, picture pixels
    QList<QPointF> offsets; // each vertex, picture pixels from the centre (y down)
    QList<float> fade;      // each vertex: 0 opaque, 1 gone
    QList<quint16> indices; // three per triangle
    bool valid() const { return !indices.isEmpty(); }
};

// The convex hull of whole-pixel points, in order around it (Andrew's chain).
inline QList<QPointF> faceInsetHull(QList<QPointF> points)
{
    for (QPointF &point : points)
        point = QPointF(int(point.x()), int(point.y()));
    std::sort(points.begin(), points.end(), [](const QPointF &a, const QPointF &b) { return a.x() < b.x() || (a.x() == b.x() && a.y() < b.y()); });
    points.erase(std::unique(points.begin(), points.end()), points.end());
    if (points.size() < 3)
        return points;
    const auto cross = [](const QPointF &o, const QPointF &a, const QPointF &b) {
        return (a.x() - o.x()) * (b.y() - o.y()) - (a.y() - o.y()) * (b.x() - o.x());
    };
    QList<QPointF> hull;
    for (int pass = 0; pass < 2; ++pass) {
        const qsizetype start = hull.size();
        for (qsizetype i = 0; i < points.size(); ++i) {
            const QPointF &point = pass == 0 ? points[i] : points[points.size() - 1 - i];
            while (hull.size() >= start + 2 && cross(hull[hull.size() - 2], hull.last(), point) <= 0)
                hull.removeLast();
            hull.append(point);
        }
        hull.removeLast();
    }
    return hull;
}

// `outline`: the region's points in the picture. One unit of the inset is
// picture height / (2 * scaleFactor) pixels. An expansion of 1 pushes the
// outer edge out by `edge` units times the picture's height over its width:
// the client's 2.5 and a ratio of the picture's sides, read from its code as
// far as "a ratio"; which way round was settled on a capture (Lens
// 26080627228: 4.42 from the original with width over height or none, 1.74
// this way, and no nearby value does better than 1.55).
inline FaceInsetMesh buildFaceInset(const QList<QPointF> &outline, QSize picture, int subdivided, float contraction, float expansion,
                                    float scaleFactor, float edge = 2.5f)
{
    FaceInsetMesh mesh;
    if (outline.size() < 3 || picture.isEmpty() || subdivided < 3 || subdivided > 255 || !(scaleFactor > 0))
        return mesh;
    for (const QPointF &point : outline)
        mesh.centre += QPointF(int(point.x()), int(point.y()));
    mesh.centre /= double(outline.size());
    QList<QPointF> closed = faceInsetHull(outline);
    if (closed.size() < 3)
        return mesh;
    closed.append(closed.first());
    const int count = int(closed.size());
    const auto at = [&](int index) { return closed[std::clamp(index, 0, count - 1)]; };
    QList<QPointF> curve;
    for (int k = 0; k < subdivided; ++k) {
        // The curve's parameter runs evenly over the points, not over its length.
        const double t = double(k) / subdivided;
        int next = 0;
        while (next < count && t >= double(next) / count)
            ++next;
        const int before = std::clamp(next - 1, 0, count - 1), after = std::clamp(next, 0, count - 1);
        QPointF point = at(after);
        if (before != after) {
            const double s = (t - double(before) / count) * count, s2 = s * s, s3 = s2 * s;
            point = at(next - 2) * ((2 * s2 - s3 - s) / 2) + at(before) * ((3 * s3 - 5 * s2 + 2) / 2) +
                    at(after) * ((4 * s2 - 3 * s3 + s) / 2) + at(next + 1) * ((s3 - s2) / 2);
        }
        curve.append(point - mesh.centre);
    }
    const double unit = picture.height() / (2.0 * scaleFactor); // pixels
    mesh.offsets.append(QPointF());
    mesh.fade.append(0);
    for (const QPointF &point : std::as_const(curve)) {
        mesh.offsets.append(point * (1 - contraction));
        mesh.fade.append(0);
    }
    for (const QPointF &point : std::as_const(curve)) {
        const double length = std::hypot(point.x(), point.y());
        const QPointF outward = length > 1e-6 ? point / length : QPointF();
        mesh.offsets.append(point + outward * (expansion * edge * unit * picture.height() / picture.width()));
        mesh.fade.append(1);
    }
    const int n = subdivided;
    for (int k = 0; k < n; ++k) {
        const quint16 inner = quint16(1 + k), innerNext = quint16(1 + (k + 1) % n);
        const quint16 outer = quint16(1 + n + k), outerNext = quint16(1 + n + (k + 1) % n);
        mesh.indices << 0 << inner << innerNext;
        mesh.indices << inner << outer << outerNext << inner << outerNext << innerNext;
    }
    return mesh;
}
