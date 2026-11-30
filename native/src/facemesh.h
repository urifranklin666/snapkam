#pragma once

#include <QImage>
#include <QList>
#include <QPointF>
#include <array>

using FacePoints = std::array<QPointF, 75>;
using Triangle = std::array<int, 3>;

struct FaceLayer {
    enum class Blend { Multiply, SoftLight, Hue, Camera, Retouch };
    int faceIndex = 0;
    int order = 0;
    double opacity = 0;
    Blend blend = Blend::Multiply;
    bool mirrorTextureU = false;
    bool mirrorMaskU = false;
    bool drawMouth = false;
    double softSkin = 0, skinRadius = 0, sharpenEyes = 0, whitenEyes = 0, whitenTeeth = 0;
    FacePoints uv { };
    FacePoints maskUv { };
    QImage texture;
    QImage mask;
};

bool readFaceTriangles(const QString &path, QList<Triangle> &triangles);
// The triangles between the 75 face points, with or without the mouth opening filled. They are read
// from the original client's bundle when `landmarksDirectory` has its lists; otherwise the engine's
// own lists serve (tools/face_triangles.py: a triangulation of the points as a public face model
// places them). SNAPCAM_OWN_TRIANGLES=1 uses the engine's own in any case, for comparing.
// False only when the bundle's file is there and cannot be read.
bool faceTrianglesFor(const QString &landmarksDirectory, bool withMouth, QList<Triangle> &triangles);
void drawFaceLayer(QImage &frame, const FacePoints &points, const FaceLayer &layer,
    const QList<Triangle> &triangles, const QImage &camera = { });
