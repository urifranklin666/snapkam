#pragma once

#include "facemesh.h"
#include <QHash>
#include <QJsonArray>
#include <QMatrix4x4>
#include <QQuaternion>
#include <functional>

struct RotationKey {
    float time;
    QQuaternion rotation;
};

struct RigBone {
    QString name;
    int parent = -1;
    QVector3D translation, scale;
    QQuaternion rotation;
    QList<RotationKey> rotations;
};

struct MeshVertex {
    QVector3D position, normal;
    QPointF uv;
    std::array<float, 4> packedBones;
};

struct SkinBinding {
    QString name;
    QMatrix4x4 inverseBind;
};

struct WingMesh {
    QList<MeshVertex> vertices;
    QList<quint16> indices;
    QList<SkinBinding> binds;
    QList<int> rigIndices;
    QImage texture;
    QImage opacity;
    QVector3D rimColor;
    float rimIntensity = 0, rimExponent = 1;
    float roughness = 1, metallic = 0, occlusion = 1;
};

struct HeadLighting {
    QVector3D lightDirection, lightColor;
    QImage diffuse;
    QList<QImage> specularMips;
    QVector3D shadowColor;
    float shadowDensity = 0, shadowBlurRadius = 0;
    int shadowTextureSize = 0;
    float exposure = 1, rotationDegrees = 0;
};

struct HeadMeshInstance {
    HeadLighting lighting;
    int faceIndex = -1;
    int receiverBone = -1;
    QRectF receiverXZ;
    QMatrix4x4 local;
    float speed = 1, offsetSeconds = 0, duration = 0;
    QList<RigBone> rig;
    QList<WingMesh> wings;
};

using ArchiveRead = std::function<QByteArray(const QByteArray &, int)>;
bool readHeadMeshes(const QJsonArray &objects, const QHash<QString, QJsonArray> &assets, QByteArrayView tail,
    const ArchiveRead &read, QList<HeadMeshInstance> &instances);
void drawHeadMeshes(QImage &frame, const QList<FacePoints> &faces, const QList<HeadMeshInstance> &instances,
    double elapsedSeconds);
