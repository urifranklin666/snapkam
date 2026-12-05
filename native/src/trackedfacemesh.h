#pragma once

#include <optional>
#include "facemeshfit.h"
#include "gpupass.h"

#include <QPointF>
#include <QSize>
#include <QVector3D>
#include <array>
#include <cmath>

// A stand-in for the engine's own face mesh (TrackingData/Mesh_V3, not
// decoded), for Lenses that draw materials on "the tracked face": the 75
// tracked face points as a 3D mesh. Every vertex lies on the camera ray
// through its tracked point, so the mesh covers the face in the picture
// exactly as a face mask does; its depth is an estimate.
//
// Texture coordinates are the standard face layout: the one 233 of the 408
// face-mask coordinate sets in the surveyed archives share. That the engine's
// face mesh uses the same layout is an assumption checked on one Lens (see
// native/lens-engine.md).

// Standard texture coordinates of the 75 points, v counted from the top row.
inline const std::array<std::array<float, 2>, 75> &standardFaceCoordinates()
{
    static const std::array<std::array<float, 2>, 75> coordinates = {{
        {0.042176f, 0.487153f}, {0.050034f, 0.560045f}, {0.068312f, 0.620651f}, {0.094898f, 0.698092f},
        {0.137781f, 0.771647f}, {0.196259f, 0.823793f}, {0.272374f, 0.864801f}, {0.360761f, 0.906846f},
        {0.505500f, 0.936027f}, {0.651094f, 0.906202f}, {0.740179f, 0.863246f}, {0.815244f, 0.821252f},
        {0.871161f, 0.768013f}, {0.911349f, 0.693912f}, {0.935981f, 0.617186f}, {0.953375f, 0.557976f},
        {0.961071f, 0.486209f}, {0.141550f, 0.425154f}, {0.190398f, 0.388542f}, {0.261150f, 0.378964f},
        {0.332630f, 0.388794f}, {0.398767f, 0.412476f}, {0.600716f, 0.412226f}, {0.668048f, 0.388749f},
        {0.740687f, 0.379184f}, {0.812402f, 0.389274f}, {0.861802f, 0.426481f}, {0.500528f, 0.449956f},
        {0.500177f, 0.495004f}, {0.499794f, 0.522222f}, {0.499353f, 0.558485f}, {0.444626f, 0.599369f},
        {0.471634f, 0.604367f}, {0.499352f, 0.609457f}, {0.527251f, 0.604827f}, {0.554210f, 0.600117f},
        {0.157412f, 0.477612f}, {0.217647f, 0.434494f}, {0.324231f, 0.435234f}, {0.403611f, 0.471437f},
        {0.328043f, 0.500339f}, {0.220157f, 0.500829f}, {0.594118f, 0.470978f}, {0.674431f, 0.434494f},
        {0.780835f, 0.434367f}, {0.840301f, 0.477583f}, {0.777087f, 0.500280f}, {0.669412f, 0.499171f},
        {0.328079f, 0.771144f}, {0.415048f, 0.742348f}, {0.457629f, 0.737240f}, {0.497949f, 0.748319f},
        {0.538753f, 0.737499f}, {0.581569f, 0.742952f}, {0.668832f, 0.771672f}, {0.597583f, 0.795555f},
        {0.559266f, 0.803216f}, {0.497426f, 0.810945f}, {0.436000f, 0.802653f}, {0.398353f, 0.794362f},
        {0.353177f, 0.771144f}, {0.463608f, 0.754561f}, {0.498001f, 0.759536f}, {0.532835f, 0.754821f},
        {0.642564f, 0.771706f}, {0.533882f, 0.791045f}, {0.497687f, 0.791045f}, {0.461907f, 0.790932f},
        {0.050865f, 0.172151f}, {0.205652f, 0.073161f}, {0.339052f, 0.029951f}, {0.500065f, 0.021309f},
        {0.662180f, 0.029672f}, {0.797056f, 0.072717f}, {0.951792f, 0.171655f}}};
    return coordinates;
}

// `points` are in frame pixels, `depth` is each point's distance in front of
// the camera (centimetres, positive), `focal` the camera's focal length in
// pixels. `triangles` index the 75 points. Without `eyes`, triangles that lie
// wholly inside an eye (points 36-41 or 42-47) are left out. Positions are in
// the camera's space: x right, y up, looking down -z.
// How the face mesh's texture layout differs from the standard face-mask one:
// coordinates are scaled about the middle of the texture and then shifted.
struct FaceLayout {
    float scaleU = 1, scaleV = 1, shiftU = 0, shiftV = 0;
};

template <typename Triangles>
GpuMesh3D trackedFaceMesh(const std::array<QPointF, 75> &points, const std::array<float, 75> &depth, QSize frame, double focal,
                          const Triangles &triangles, bool eyes, const FaceLayout &layout = {})
{
    GpuMesh3D mesh;
    if (frame.isEmpty() || focal <= 0)
        return mesh;
    std::array<QVector3D, 75> position, normal{};
    for (int i = 0; i < 75; ++i)
        position[i] = QVector3D(float((points[i].x() - frame.width() / 2.0) / focal * depth[i]),
                                float(-(points[i].y() - frame.height() / 2.0) / focal * depth[i]), -depth[i]);
    const auto inEye = [](int index) { return index >= 36 && index <= 47 ? (index <= 41 ? 1 : 2) : 0; };
    for (const auto &triangle : triangles) {
        const int a = triangle[0], b = triangle[1], c = triangle[2];
        if (a < 0 || b < 0 || c < 0 || a >= 75 || b >= 75 || c >= 75)
            continue;
        if (!eyes && inEye(a) && inEye(a) == inEye(b) && inEye(a) == inEye(c))
            continue;
        // Area-weighted face normal, turned toward the camera.
        QVector3D face = QVector3D::crossProduct(position[b] - position[a], position[c] - position[a]);
        const bool away = face.z() < 0;
        if (away)
            face = -face;
        normal[a] += face;
        normal[b] += face;
        normal[c] += face;
        // Wound counter-clockwise as the camera sees it, so back-face culling keeps it.
        mesh.indices << quint16(a) << quint16(away ? c : b) << quint16(away ? b : c);
    }
    const auto &coordinates = standardFaceCoordinates();
    for (int i = 0; i < 75; ++i) {
        const QVector3D n = normal[i].isNull() ? QVector3D(0, 0, 1) : normal[i].normalized();
        // Textures are uploaded bottom row first, so v is flipped, as for face masks.
        const float u = 0.5f + (coordinates[i][0] - 0.5f) * layout.scaleU + layout.shiftU;
        const float v = 1 - (0.5f + (coordinates[i][1] - 0.5f) * layout.scaleV + layout.shiftV);
        mesh.vertices << position[i].x() << position[i].y() << position[i].z() << 1 << n.x() << n.y() << n.z() << 1 << 0 << 0 << 1
                      << u << v << u << v;
    }
    return mesh;
}

// The original's own face mesh, fitted to a face (facemeshfit.h), as geometry
// in camera space. `skin` is the face itself; `eyes`, `eyeCorners` and `mouth`
// add the patches that close those openings.
inline GpuMesh3D fittedFaceMesh(const FaceMeshModel &model, const FaceMeshFit &fit, bool skin, bool eyes, bool eyeCorners, bool mouth)
{
    GpuMesh3D mesh;
    if (!fit.valid || model.isEmpty())
        return mesh;
    const int count = model.textureVertexCount();
    std::vector<QVector3D> normal(static_cast<size_t>(count));
    const bool wanted[FaceMeshModel::PartCount] = {skin, eyes, eyeCorners, eyes, eyeCorners, mouth};
    int start = 0;
    for (int part = 0; part < FaceMeshModel::PartCount; ++part) {
        const int end = model.partEnds[size_t(part)];
        for (int t = wanted[part] ? start : end; t < end; ++t) {
            const quint16 a = model.corners[size_t(3 * t)], b = model.corners[size_t(3 * t + 1)], c = model.corners[size_t(3 * t + 2)];
            const QVector3D pa = fit.vertices[size_t(model.positionOf(a))], pb = fit.vertices[size_t(model.positionOf(b))],
                            pc = fit.vertices[size_t(model.positionOf(c))];
            // Area-weighted normal, turned toward the camera (which is at the
            // origin), and the triangle wound to match, as for the stand-in.
            QVector3D face = QVector3D::crossProduct(pb - pa, pc - pa);
            const bool away = QVector3D::dotProduct(face, pa) > 0;
            if (away)
                face = -face;
            normal[a] += face;
            normal[b] += face;
            normal[c] += face;
            mesh.indices << a << (away ? c : b) << (away ? b : c);
        }
        start = end;
    }
    for (int i = 0; i < count; ++i) {
        const QVector3D p = fit.vertices[size_t(model.positionOf(i))];
        const QVector3D n = normal[size_t(i)].isNull() ? QVector3D(0, 0, 1) : normal[size_t(i)].normalized();
        const QVector2D uv = model.coordinates[size_t(i)];
        mesh.vertices << p.x() << p.y() << p.z() << 1 << n.x() << n.y() << n.z() << 1 << 0 << 0 << 1 << uv.x() << uv.y() << uv.x() << uv.y();
    }
    return mesh;
}

// An iris as the landmark model saw it: its middle and its radius, in frame pixels.
struct TrackedIris {
    QPointF centre;
    double radius = 0;
};

// The iris inside one eye's outline (`lids`, the six landmarks around the eye), from what the
// tracker's helper read besides the points (FaceTracker::meshExtras: `scores` numbers, then two
// irises of five points each, the middle first and four on the rim). The iris whose middle is
// nearer the eye is taken, so the order the model gives them in does not matter. Nothing when
// the helper read none, or the nearest is outside the eye (a closed or hidden one).
inline std::optional<TrackedIris> trackedIris(const QList<float> &extra, int scores, const std::array<QPointF, 6> &lids)
{
    if (extra.size() < scores + 20)
        return std::nullopt;
    QPointF middle;
    for (const QPointF &lid : lids)
        middle += lid / 6;
    const QPointF across = lids[3] - lids[0];
    const double width = std::hypot(across.x(), across.y());
    std::optional<TrackedIris> best;
    double nearest = width / 2;
    for (int eye = 0; eye < 2; ++eye) {
        const auto point = [&](int i) { return QPointF(extra[scores + (eye * 5 + i) * 2], extra[scores + (eye * 5 + i) * 2 + 1]); };
        const QPointF centre = point(0);
        const double away = std::hypot(centre.x() - middle.x(), centre.y() - middle.y());
        if (away >= nearest)
            continue;
        double radius = 0;
        for (int i = 1; i < 5; ++i)
            radius += std::hypot(point(i).x() - centre.x(), point(i).y() - centre.y()) / 4;
        if (radius <= 0)
            continue;
        nearest = away;
        best = TrackedIris{centre, radius};
    }
    return best;
}

// The picture an EyeColorVisual draws over one iris: a disc around `centre`
// (frame pixels) of `radius`, opaque inside `inner` of the radius and fading
// to nothing at `outer`, kept inside the eye's outline (`lids`, the six
// landmarks around the eye) so that the lids cover it. The texture spans the
// disc's square.
inline GpuMesh irisMesh(QPointF centre, double radius, float inner, float outer, const std::array<QPointF, 6> &lids, QSize frame)
{
    GpuMesh mesh;
    if (radius <= 0 || frame.isEmpty())
        return mesh;
    // How far from the centre the outline is along a direction; the centre is taken to be inside.
    const auto reach = [&](QPointF direction) {
        double nearest = 1e30;
        for (int i = 0; i < 6; ++i) {
            const QPointF a = lids[size_t(i)] - centre, edge = lids[size_t((i + 1) % 6)] - lids[size_t(i)];
            const double cross = direction.x() * edge.y() - direction.y() * edge.x();
            if (std::abs(cross) < 1e-9)
                continue;
            const double along = (a.x() * edge.y() - a.y() * edge.x()) / cross, onEdge = (a.x() * direction.y() - a.y() * direction.x()) / cross;
            if (along > 0 && onEdge >= 0 && onEdge <= 1)
                nearest = std::min(nearest, along);
        }
        return nearest;
    };
    const auto add = [&](QPointF point, float alpha) {
        mesh.positions << float(point.x() / frame.width() * 2 - 1) << float(1 - point.y() / frame.height() * 2);
        const float u = float((point.x() - centre.x()) / (2 * radius) + 0.5), v = float(0.5 - (point.y() - centre.y()) / (2 * radius));
        mesh.texture0 << u << v;
        mesh.texture1 << u << v;
        mesh.colors << 1 << 1 << 1 << alpha;
    };
    const int steps = 32;
    add(centre, 1);
    for (int i = 0; i < steps; ++i) {
        const double angle = 2 * M_PI * i / steps;
        const QPointF direction(std::cos(angle), std::sin(angle));
        const double limit = reach(direction);
        // Where a ring is cut by a lid it stops there, at the opacity it had reached.
        const double first = std::min(double(inner) * radius, limit), second = std::min(double(outer) * radius, limit);
        const double span = (outer - inner) * radius;
        add(centre + direction * first, 1);
        add(centre + direction * second, span > 0 ? float(1 - (second - first) / span) : 0);
    }
    for (int i = 0; i < steps; ++i) {
        const quint16 a = quint16(1 + 2 * i), b = quint16(1 + 2 * ((i + 1) % steps));
        mesh.indices << 0 << a << b << a << quint16(a + 1) << b << b << quint16(a + 1) << quint16(b + 1);
    }
    return mesh;
}
