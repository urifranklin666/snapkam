#pragma once

// A LookAt component: it turns its object so that one of the object's axes
// points at a target, or lies along the target's own direction, with a second
// axis kept as near to an "up" direction as that allows. The object stays
// where its parent puts it and keeps its size.
//
// The numbers are the scene's own (fields "aimvector", "worldup" and
// "lookAtMode"), which count from one in the order the editor lists the
// choices. That order is read off the scripting names and one stored
// example (a sprite that faces the camera stores 6, "ZAimYUp"): it has not
// been checked choice by choice against the original.

#include <QMatrix4x4>
#include <QQuaternion>
#include <QVector3D>
#include <cmath>

struct LensLookAt {
    bool on = false;
    int aim = 6;  // 1 XAimYUp, 2 XAimZUp, 3 YAimXUp, 4 YAimZUp, 5 ZAimXUp, 6 ZAimYUp, then the same six with the aim axis reversed
    int up = 2;   // 1 to 3 the scene's x, y, z; 4 to 6 the target's; 7 to 9 the object's own before turning
    int mode = 1; // 1 toward the target's place, 2 along the target's z axis
    QQuaternion offset;
    // The turned object: its rig node (or -1) and its stored matrix, in the head's space under a Head and in the world otherwise.
    int node = -1;
    QMatrix4x4 stored;
    int targetNode = -1;
    QMatrix4x4 target; // the target in the world, as the scene stores it
};

namespace lookat {

inline QVector3D axisOf(const QMatrix4x4 &matrix, int axis)
{
    return matrix.column(axis).toVector3D();
}

// The rotation whose axes are these three (taken as unit and square to each other).
inline QQuaternion fromAxes(const QVector3D &x, const QVector3D &y, const QVector3D &z)
{
    return QQuaternion::fromAxes(x, y, z);
}

} // namespace lookat

// `object` (a world matrix) turned as the LookAt asks, toward `target` (a world matrix).
inline QMatrix4x4 lookAtTurned(const LensLookAt &look, const QMatrix4x4 &object, const QMatrix4x4 &target)
{
    using namespace lookat;
    const QVector3D position = axisOf(object, 3);
    QVector3D own[3], scale;
    for (int i = 0; i < 3; ++i) {
        own[i] = axisOf(object, i);
        scale[i] = own[i].length();
        own[i] = scale[i] > 0 ? own[i] / scale[i] : QVector3D(i == 0, i == 1, i == 2);
    }
    const int choice = look.aim >= 1 && look.aim <= 12 ? look.aim - 1 : 5;
    static const int aimAxes[6] = {0, 0, 1, 1, 2, 2}, upAxes[6] = {1, 2, 0, 2, 0, 1};
    const int a = aimAxes[choice % 6], b = upAxes[choice % 6], c = 3 - a - b;
    QVector3D toward = look.mode == 2 ? axisOf(target, 2) : axisOf(target, 3) - position;
    if (toward.lengthSquared() < 1e-12f)
        return object;
    toward.normalize();
    if (choice >= 6)
        toward = -toward;
    const int upChoice = look.up >= 1 && look.up <= 9 ? look.up - 1 : 1;
    QVector3D upward = upChoice < 3 ? QVector3D(upChoice == 0, upChoice == 1, upChoice == 2)
                       : upChoice < 6 ? axisOf(target, upChoice - 3).normalized()
                                      : own[upChoice - 6];
    // Square to the aim. When the two run together, any direction square to the aim will do.
    upward -= toward * QVector3D::dotProduct(upward, toward);
    if (upward.lengthSquared() < 1e-8f) {
        const QVector3D other = std::abs(toward.x()) < 0.9f ? QVector3D(1, 0, 0) : QVector3D(0, 1, 0);
        upward = other - toward * QVector3D::dotProduct(other, toward);
    }
    upward.normalize();
    QVector3D axes[3];
    axes[a] = toward;
    axes[b] = upward;
    // The third axis completes a right-handed set: x cross y is z, y cross z is x, z cross x is y.
    axes[c] = (b == (a + 1) % 3) ? QVector3D::crossProduct(toward, upward) : QVector3D::crossProduct(upward, toward);
    const QQuaternion turn = fromAxes(axes[0], axes[1], axes[2]) * look.offset;
    QMatrix4x4 out;
    out.translate(position);
    out.rotate(turn);
    out.scale(scale);
    return out;
}
