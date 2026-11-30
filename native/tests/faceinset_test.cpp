#include "faceinset.h"

#include <QtGlobal>

int main()
{
    // The hull drops a point inside and keeps the corners.
    const QList<QPointF> square{{100, 100}, {200, 100}, {200, 180}, {100, 180}, {150, 140}};
    if (faceInsetHull(square).size() != 4)
        qFatal("The hull of a square with a point inside has four corners");
    const FaceInsetMesh mesh = buildFaceInset(square, QSize(1280, 720), 64, 0.2f, 0.5f, 13);
    if (!mesh.valid() || mesh.offsets.size() != 129 || mesh.fade.size() != 129 || mesh.indices.size() != 64 * 9)
        qFatal("A 64-step inset has a centre, two rings and 192 triangles");
    if (std::abs(mesh.centre.x() - 150) > 1e-6 || std::abs(mesh.centre.y() - 140) > 1e-6)
        qFatal("The centre is the mean of the outline points");
    // The curve starts at the hull's first point; the inner ring is pulled in by the contraction.
    const QPointF first = faceInsetHull(square).first() - mesh.centre;
    if (std::hypot(mesh.offsets[1].x() - first.x() * 0.8, mesh.offsets[1].y() - first.y() * 0.8) > 1e-6 || mesh.fade[1] != 0)
        qFatal("The inner ring is the curve pulled in, opaque");
    // The outer ring is pushed out by expansion * 2.5 units * height / width; a unit is height / (2 * scaleFactor) pixels.
    const QPointF outer = mesh.offsets[65];
    const double pushed = std::hypot(outer.x(), outer.y()) - std::hypot(first.x(), first.y());
    if (std::abs(pushed - 0.5 * 2.5 * (720 / 26.0) * 720 / 1280) > 1e-3 || mesh.fade[65] != 1)
        qFatal("The outer ring is the curve pushed out, faded: %f", pushed);
    // Every sample lies within the hull's bounds, give or take the curve's overshoot.
    for (int k = 1; k <= 64; ++k)
        if (std::abs(mesh.offsets[k].x()) > 60 || std::abs(mesh.offsets[k].y()) > 50)
            qFatal("An inner point strays: %f %f", mesh.offsets[k].x(), mesh.offsets[k].y());
    for (quint16 index : mesh.indices)
        if (index >= mesh.offsets.size())
            qFatal("An index is out of range");
    if (buildFaceInset({{1, 1}, {2, 2}}, QSize(1280, 720), 64, 0, 0, 13).valid() || buildFaceInset(square, QSize(), 64, 0, 0, 13).valid() ||
        !faceInsetOutline(4).isEmpty() || faceInsetOutline(0).size() != 8 || faceInsetOutline(5).size() != 16)
        qFatal("Bad input gives no mesh; region 4 has no outline");
    return 0;
}
