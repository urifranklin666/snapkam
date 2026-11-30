#include "densefacemesh.h"

#include <QTemporaryFile>
#include <cstdio>

// The tracker's own face mesh as geometry, without a tracker: a made-up mesh file and made-up points.
static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAIL %s\n", what);
    }
}

int main()
{
    // 468 points on a 26 by 18 grid, 0.5 apart, bulging toward the camera in the middle; two triangles.
    QTemporaryFile file;
    check(file.open(), "a temporary mesh file");
    QByteArray text;
    for (int i = 0; i < 468; ++i) {
        const double x = (i % 26 - 12.5) * 0.5, y = (i / 26 - 8.5) * 0.5;
        text += QByteArray("v ") + QByteArray::number(x) + ' ' + QByteArray::number(y) + ' ' + QByteArray::number(3 - (x * x + y * y) * 0.05) + '\n';
    }
    for (int i = 0; i < 468; ++i)
        text += QByteArray("vt ") + QByteArray::number((i % 26) / 25.0) + ' ' + QByteArray::number((i / 26) / 17.0) + '\n';
    // Two triangles of the face, one inside the left eye's ring of points and one inside the inner lips'.
    text += "f 1/1 2/2 27/27\nf 34/34 264/264 300/300\nf 34/34 8/8 164/164\nf 79/79 96/96 89/89\n";
    file.write(text);
    file.flush();

    DenseFaceMesh model;
    QString error;
    check(loadDenseFaceMesh(file.fileName(), model, error), "a mesh file with 468 points loads");
    check(model.positions.size() == 468 && model.coordinates.size() == 468 && model.indices.size() == 12 && model.opening == QList<quint8>({0, 0, 1, 2}),
          "with its points, layout and triangles, each known as face, eye or mouth");
    DenseFaceMesh none;
    check(!loadDenseFaceMesh(file.fileName() + ".missing", none, error) && none.isEmpty(), "a missing file gives no mesh");

    // The tracked points: the model's own shape seen from 40 units away with a focal length of 1000, in a 1280 by 720 picture.
    const QSize frame(1280, 720);
    const double focal = 1000;
    QList<QPointF> points;
    QVector3D middle;
    for (const QVector3D &p : model.positions)
        middle += p / 468;
    for (const QVector3D &p : model.positions) {
        const double z = 40 - (p.z() - middle.z());
        points.append(QPointF(640 + focal * p.x() / z, 360 - focal * p.y() / z));
    }
    const GpuMesh3D mesh = denseFaceGeometry(model, points, frame, focal, QQuaternion(), 40, false);
    check(mesh.vertices.size() == 468 * 15 && mesh.indices.size() == 6, "one vertex a point, the model's triangles");
    // Each vertex is where the model's point was: x, y and the distance.
    double worst = 0;
    for (int i = 0; i < 468; ++i) {
        const QVector3D want(model.positions[i].x(), model.positions[i].y(), -(40 - (model.positions[i].z() - middle.z())));
        const QVector3D got(mesh.vertices[i * 15], mesh.vertices[i * 15 + 1], mesh.vertices[i * 15 + 2]);
        worst = std::max(worst, double((want - got).length()));
    }
    check(worst < 0.05, "the points come back where the model had them, at their own distances");
    check(std::abs(mesh.vertices[5 * 15 + 11] - 5 / 25.0f) < 1e-5f && std::abs(mesh.vertices[30 * 15 + 12] - 1 / 17.0f) < 1e-5f, "the layout is the file's");
    const GpuMesh3D flipped = denseFaceGeometry(model, points, frame, focal, QQuaternion(), 40, true);
    check(std::abs(flipped.vertices[30 * 15 + 12] - (1 - 1 / 17.0f)) < 1e-5f, "or upside down when asked");
    // Normals face the camera.
    check(mesh.vertices[0 * 15 + 6] > 0 && mesh.vertices[33 * 15 + 6] > 0, "normals of points in a triangle face the camera");
    check(denseFaceGeometry(model, points, frame, focal, QQuaternion(), 40, false, true, false).indices.size() == 9,
          "the eyes closed: the model's own triangle inside the ring joins the face");
    check(denseFaceGeometry(model, points, frame, focal, QQuaternion(), 40, false, true, true).indices.size() == 12, "and the mouth");
    check(denseFaceGeometry(model, points, frame, focal, QQuaternion(), 40, false, false, true, false, false).indices.size() == 3, "the mouth without the face");
    {
        // The mesh's own pieces: a file with the same points, groups, and texture points of their own.
        QTemporaryFile pieces;
        check(pieces.open(), "a temporary pieces file");
        pieces.write(text.left(text.indexOf("vt ")));
        pieces.write("g left_eye\nvt 0.1 0.2\nvt 0.3 0.2\nvt 0.2 0.4\nf 34/1 8/2 164/3\n"
                     "g right_eye_corner\nvt 0.6 0.6\nvt 0.7 0.6\nvt 0.7 0.7\nf 264/4 250/5 391/6\n"
                     "g mouth\nvt 0.5 0.1\nvt 0.6 0.1\nvt 0.6 0.2\nf 79/7 96/8 89/9\nf 79/7 89/9 179/8\n"
                     "g something_else\nf 1/1 2/2 3/3\n");
        pieces.flush();
        DenseFaceMesh withPieces = model;
        check(loadDenseFacePatches(pieces.fileName(), withPieces, error), "the pieces load");
        check(withPieces.eyes.points.size() == 3 && withPieces.eyeCorners.points.size() == 3 && withPieces.mouth.points.size() == 6,
              "into eyes, eye corners and mouth; other groups are passed over");
        check(loadDenseFacePatches(pieces.fileName() + ".missing", withPieces, error) && withPieces.mouth.points.size() == 6, "a missing file changes nothing");
        const GpuMesh3D all = denseFaceGeometry(withPieces, points, frame, focal, QQuaternion(), 40, false, true, true, true, true);
        check(all.indices.size() == 6 + 3 + 3 + 6 && all.vertices.size() == (468 + 12) * 15,
              "each piece corner is a vertex of its own, after the 468; the model's own triangles in the openings give way to the pieces");
        check(std::abs(all.vertices[468 * 15 + 11] - 0.1f) < 1e-5f && std::abs(all.vertices[468 * 15 + 12] - 0.2f) < 1e-5f, "with the piece's own place in the texture");
        check(std::abs(all.vertices[468 * 15] - model.positions[33].x()) < 0.05f, "at its point's place");
        const GpuMesh3D eyesOnly = denseFaceGeometry(withPieces, points, frame, focal, QQuaternion(), 40, false, true, false, false, false);
        check(eyesOnly.indices.size() == 3, "the eyes without the face: the eye pieces alone, no fan and no face");
        const GpuMesh3D faceOnly = denseFaceGeometry(withPieces, points, frame, focal, QQuaternion(), 40, false, false, false, false, true);
        check(faceOnly.indices.size() == 6 && faceOnly.vertices.size() == 468 * 15, "the face without its openings");
    }
    check(denseFaceGeometry(model, points.mid(0, 100), frame, focal, QQuaternion(), 40, false).indices.isEmpty(), "too few points, no mesh");

    if (failures)
        return 1;
    printf("dense face mesh tests passed\n");
    return 0;
}
