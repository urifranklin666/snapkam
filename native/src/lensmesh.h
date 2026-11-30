#pragma once

#include "gpupass.h"

#include <QByteArray>
#include <QMatrix4x4>
#include <QStringList>
#include <QString>
#include <memory>

// Reads a .mesh member of a Lens archive into the 15-float vertex layout the
// GPU runner draws (see GpuMesh3D). The file is a record tree (version 1 or 2)
// naming the vertex layout, followed by the vertex and index bytes. Attributes
// the file lacks are filled in: normal +z, tangent +x, texture1 as texture0.
// Returns null with `error` set for files this does not read: other index
// types or topologies, data out of bounds, and a skinned mesh when `skin` is
// null.
struct LensMeshSkin {
    QStringList bones;             // names, as the Skin component maps them to scene objects
    QList<QMatrix4x4> inverseBind; // per bone: from the mesh's rest pose into the bone's space
    // Four per vertex: a bone index (into `bones`) plus that bone's weight as
    // the fraction, the way the file packs them.
    QList<float> packed;
};
std::shared_ptr<GpuMesh3D> readLensMesh(const QByteArray &data, QString &error, LensMeshSkin *skin = nullptr);

// The mesh with every vertex moved by its bones. `boneMatrices` has each
// bone's current matrix, in the order of `skin.bones`.
GpuMesh3D skinLensMesh(const GpuMesh3D &rest, const LensMeshSkin &skin, const QList<QMatrix4x4> &boneMatrices);
