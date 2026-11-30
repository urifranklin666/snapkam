#pragma once

#include "headmesh.h"

struct EyeMesh {
    int faceIndex;
    int corner;
    int order;
    QList<QVector3D> vertices;
    QList<quint16> indices;
    QVector3D innerColor, outerColor, pupilColor;
    float irisScale, pupilScale;
};

struct FaceProjection {
    enum class Kind { Mouth, Eyeshadow };
    Kind kind;
    int faceIndex, order;
    double opacity;
    QImage texture;
};

QList<EyeMesh> readEyeMeshes(const QJsonArray &objects, const QHash<QString, QJsonArray> &assets,
    const ArchiveRead &read, QList<FaceProjection> &projections);
void drawEyeMesh(QImage &frame, const FacePoints &face, const EyeMesh &eye);
void drawFaceProjection(QImage &frame, const FacePoints &face, const QList<Triangle> &triangles,
    const FaceProjection &projection);
