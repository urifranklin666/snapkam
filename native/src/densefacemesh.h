#pragma once

// The tracked face as a mesh without the original client's face mesh files:
// the 468 points our own face mesh tracker follows (tools/face_landmarks.py),
// joined by the triangles of the public model those points belong to, with a
// texture layout read from a mesh file next to the bundle's other folders
// (`FaceMesh/face_mesh_uv.obj`: one "v" and one "vt" line per point, in the
// tracker's order, and "f a/a b/b c/c" lines).
//
// The points come from the tracker in picture pixels. Their distance from the
// camera is taken from the model's own shape, turned and placed by the head
// pose: it only decides the perspective, since the picture gives the rest.

#include "gpupass.h"

#include <QFile>
#include <QList>
#include <QPointF>
#include <QQuaternion>
#include <QSize>
#include <QVector2D>
#include <QVector3D>
#include <cmath>

struct DenseFaceMesh {
    QList<QVector3D> positions; // the model's own shape, in its own units
    QList<QVector2D> coordinates;
    QList<quint16> indices;
    // What each of the model's triangles is: 0 the face, 1 inside an eye's ring of points, 2 inside the
    // inner lips' ring. The public model is one closed surface; the original's face has openings there,
    // filled by pieces a Lens switches on one by one.
    QList<quint8> opening;
    // The pieces that close the openings (`FaceMesh/face_mesh_patches.obj`): triangles over the same
    // 468 points with texture coordinates of their own, a corner at a time.
    struct Patch {
        QList<quint16> points;      // three a triangle
        QList<QVector2D> coordinates; // one for each of `points`
    };
    Patch eyes, eyeCorners, mouth;
    // Where an eyeball's middle is from the middle of its eye's ring of points, in the head's own
    // directions and the model's units (`FaceMesh/eyeball_centres.json`; these stand without it):
    // a little inward and down, and behind the opening. For the eye at negative x; mirrored for the other.
    QVector3D eyeballOffset{0.223f, -0.241f, -1.251f};
    bool isEmpty() const { return positions.isEmpty() || indices.isEmpty(); }
};

// Reads the pieces into `mesh`: groups "left_eye", "right_eye", "left_eye_corner", "right_eye_corner"
// and "mouth", each with "vt" lines and faces "point/vt" over the 468 points. A missing file is no error.
inline bool loadDenseFacePatches(const QString &path, DenseFaceMesh &mesh, QString &error)
{
    QFile file(path);
    if (!file.exists())
        return true;
    if (!file.open(QIODevice::ReadOnly) || file.size() > 4 * 1024 * 1024) {
        error = QStringLiteral("Could not read the face mesh pieces %1.").arg(path);
        return false;
    }
    QList<QVector2D> coordinates;
    DenseFaceMesh::Patch eyes, corners, mouth, *into = nullptr;
    while (!file.atEnd()) {
        const QList<QByteArray> words = file.readLine().simplified().split(' ');
        if (words.size() == 2 && words[0] == "g") {
            into = words[1] == "left_eye" || words[1] == "right_eye" ? &eyes
                   : words[1] == "left_eye_corner" || words[1] == "right_eye_corner" ? &corners
                   : words[1] == "mouth" ? &mouth
                                         : nullptr;
        } else if (words.size() >= 3 && words[0] == "vt") {
            coordinates.append(QVector2D(words[1].toFloat(), words[2].toFloat()));
        } else if (words.size() == 4 && words[0] == "f" && into) {
            for (int i = 1; i < 4; ++i) {
                const QList<QByteArray> parts = words[i].split('/');
                const int point = parts[0].toInt(), coordinate = parts.size() > 1 ? parts[1].toInt() : 0;
                if (point < 1 || point > mesh.positions.size() || coordinate < 1 || coordinate > coordinates.size()) {
                    error = QStringLiteral("The face mesh pieces name a point or texture point they do not have.");
                    return false;
                }
                into->points.append(quint16(point - 1));
                into->coordinates.append(coordinates[coordinate - 1]);
            }
        }
    }
    mesh.eyes = eyes;
    mesh.eyeCorners = corners;
    mesh.mouth = mouth;
    return true;
}

inline bool loadDenseFaceMesh(const QString &path, DenseFaceMesh &mesh, QString &error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 4 * 1024 * 1024) {
        error = QStringLiteral("Could not read the face mesh %1.").arg(path);
        return false;
    }
    DenseFaceMesh read;
    while (!file.atEnd()) {
        const QList<QByteArray> words = file.readLine().simplified().split(' ');
        if (words.size() == 4 && words[0] == "v") {
            read.positions.append(QVector3D(words[1].toFloat(), words[2].toFloat(), words[3].toFloat()));
        } else if (words.size() >= 3 && words[0] == "vt") {
            read.coordinates.append(QVector2D(words[1].toFloat(), words[2].toFloat()));
        } else if (words.size() == 4 && words[0] == "f") {
            for (int i = 1; i < 4; ++i) {
                const QList<QByteArray> parts = words[i].split('/');
                const int vertex = parts[0].toInt();
                if (vertex < 1 || (parts.size() > 1 && !parts[1].isEmpty() && parts[1].toInt() != vertex)) {
                    error = QStringLiteral("The face mesh's triangles do not use one texture point per vertex.");
                    return false;
                }
                read.indices.append(quint16(vertex - 1));
            }
        }
    }
    if (read.positions.size() != 468 || read.coordinates.size() != read.positions.size() || read.indices.isEmpty()) {
        error = QStringLiteral("The face mesh has %1 points and %2 texture points, not 468 of each.")
                    .arg(read.positions.size())
                    .arg(read.coordinates.size());
        return false;
    }
    for (quint16 index : std::as_const(read.indices))
        if (index >= read.positions.size()) {
            error = QStringLiteral("The face mesh names a point it does not have.");
            return false;
        }
    static const std::initializer_list<quint16> rings[3] = {
        {33, 7, 163, 144, 145, 153, 154, 155, 133, 173, 157, 158, 159, 160, 161, 246},
        {263, 249, 390, 373, 374, 380, 381, 382, 362, 398, 384, 385, 386, 387, 388, 466},
        {78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308, 415, 310, 311, 312, 13, 82, 81, 80, 191}};
    const auto within = [&](const std::initializer_list<quint16> &ring, quint16 a, quint16 b, quint16 c) {
        const auto has = [&](quint16 v) { return std::find(ring.begin(), ring.end(), v) != ring.end(); };
        return has(a) && has(b) && has(c);
    };
    for (qsizetype t = 0; t + 2 < read.indices.size(); t += 3) {
        const quint16 a = read.indices[t], b = read.indices[t + 1], c = read.indices[t + 2];
        read.opening.append(within(rings[0], a, b, c) || within(rings[1], a, b, c) ? 1 : within(rings[2], a, b, c) ? 2 : 0);
    }
    mesh = read;
    return true;
}

// The 468 points in the tracking camera's space, and in `unit` how long one of the model's units is there.
inline QList<QVector3D> denseFacePositions(const DenseFaceMesh &model, const QList<QPointF> &points, QSize frame, double focal,
                                           const QQuaternion &rotation, float depth, float &unit)
{
    const qsizetype count = model.positions.size();
    // The model's units in the camera's: from the outer eye corners (points 33 and 263), which
    // the picture shows `apart` pixels from each other.
    const QPointF across = points[263] - points[33];
    const double apart = std::hypot(across.x(), across.y());
    const QVector3D between = rotation.rotatedVector(model.positions[263] - model.positions[33]);
    const double modelApart = std::hypot(between.x(), between.y());
    unit = modelApart > 1e-6 ? float(apart * depth / focal / modelApart) : 1;
    // The model's middle stands at the face's distance.
    QVector3D middle;
    for (const QVector3D &position : model.positions)
        middle += position / float(count);
    QList<QVector3D> position(count);
    for (qsizetype i = 0; i < count; ++i) {
        const float z = depth - rotation.rotatedVector(model.positions[i] - middle).z() * unit;
        position[i] = QVector3D(float((points[i].x() - frame.width() / 2.0) / focal * z), float(-(points[i].y() - frame.height() / 2.0) / focal * z), -z);
    }
    return position;
}

// The middle of an eyeball in the tracking camera's space: `first` is the eye at the model's negative x
// (on the left of the picture). The eye's ring of points follows the person; the offset puts the ball behind the opening.
inline QVector3D denseEyeballCentre(const DenseFaceMesh &model, const QList<QPointF> &points, QSize frame, double focal,
                                    const QQuaternion &rotation, float depth, bool first)
{
    static const quint16 rings[2][16] = {{33, 7, 163, 144, 145, 153, 154, 155, 133, 173, 157, 158, 159, 160, 161, 246},
                                         {263, 249, 390, 373, 374, 380, 381, 382, 362, 398, 384, 385, 386, 387, 388, 466}};
    float unit = 1;
    const QList<QVector3D> position = denseFacePositions(model, points, frame, focal, rotation, depth, unit);
    QVector3D middle;
    for (quint16 point : rings[first ? 0 : 1])
        middle += position[point] / 16;
    // SNAPCAM_EYEBALL_BACK sets how far behind the opening the ball sits, for fitting it.
    static const float back = qEnvironmentVariable("SNAPCAM_EYEBALL_BACK", "0").toFloat();
    const QVector3D offset(first ? model.eyeballOffset.x() : -model.eyeballOffset.x(), model.eyeballOffset.y(), back != 0 ? -back : model.eyeballOffset.z());
    return middle + rotation.rotatedVector(offset) * unit;
}

// The mesh at the tracked points (468, in `frame` pixels), in the tracking camera's space.
// `rotation` is the head pose's turn and `depth` the face's distance from the camera (its middle's).
// `flipV` turns the texture layout upside down (see the caller).
// `skin` is the face itself, with the eyes and the mouth open; `eyes`, `eyeCorners` and `mouth` close
// those openings. With the mesh's own pieces (face_mesh_patches.obj) each opening gets its piece, with
// its own place in the texture. Without them the model's own triangles inside the opening serve, with
// the face's layout.
inline GpuMesh3D denseFaceGeometry(const DenseFaceMesh &model, const QList<QPointF> &points, QSize frame, double focal,
                                   const QQuaternion &rotation, float depth, bool flipV, bool eyes = false, bool mouth = false,
                                   bool eyeCorners = false, bool skin = true)
{
    GpuMesh3D mesh;
    if (model.isEmpty() || points.size() < model.positions.size() || frame.isEmpty() || focal <= 0 || depth <= 0)
        return mesh;
    const qsizetype count = model.positions.size();
    float unit = 1;
    const QList<QVector3D> position = denseFacePositions(model, points, frame, focal, rotation, depth, unit);
    QList<QVector3D> normal(count);
    const bool pieces = !model.eyes.points.isEmpty() || !model.mouth.points.isEmpty();
    for (qsizetype t = 0; t + 2 < model.indices.size(); t += 3) {
        const quint16 a = model.indices[t], b = model.indices[t + 1], c = model.indices[t + 2];
        QVector3D face = QVector3D::crossProduct(position[b] - position[a], position[c] - position[a]);
        const bool away = face.z() < 0;
        if (away)
            face = -face;
        // The normals are taken from the whole surface, whatever part of it is drawn.
        normal[a] += face;
        normal[b] += face;
        normal[c] += face;
        const int kind = t / 3 < model.opening.size() ? model.opening[t / 3] : 0;
        const bool drawn = kind == 0 ? skin : !pieces && (kind == 1 ? eyes : mouth);
        // Wound counter-clockwise as the camera sees it, so back-face culling keeps it.
        if (drawn)
            mesh.indices << a << (away ? c : b) << (away ? b : c);
    }
    const auto vertex = [&](qsizetype i, QVector2D at) {
        const QVector3D n = normal[i].isNull() ? QVector3D(0, 0, 1) : normal[i].normalized();
        const float u = at.x(), v = flipV ? 1 - at.y() : at.y();
        mesh.vertices << position[i].x() << position[i].y() << position[i].z() << 1 << n.x() << n.y() << n.z() << 1 << 0 << 0 << 1 << u << v << u << v;
    };
    for (qsizetype i = 0; i < count; ++i)
        vertex(i, model.coordinates[i]);
    // The pieces: a vertex of their own for every corner, since a point's place in the texture differs from the face's.
    const auto piece = [&](const DenseFaceMesh::Patch &patch) {
        for (qsizetype t = 0; t + 2 < patch.points.size(); t += 3) {
            const quint16 a = patch.points[t], b = patch.points[t + 1], c = patch.points[t + 2];
            const bool away = QVector3D::crossProduct(position[b] - position[a], position[c] - position[a]).z() < 0;
            const quint16 first = quint16(mesh.vertices.size() / 15);
            vertex(a, patch.coordinates[t]);
            vertex(away ? c : b, patch.coordinates[away ? t + 2 : t + 1]);
            vertex(away ? b : c, patch.coordinates[away ? t + 1 : t + 2]);
            mesh.indices << first << quint16(first + 1) << quint16(first + 2);
        }
    };
    if (pieces && eyes)
        piece(model.eyes);
    if (pieces && eyeCorners)
        piece(model.eyeCorners);
    if (pieces && mouth)
        piece(model.mouth);
    return mesh;
}
