#pragma once

#include "facemesh.h"
#include <QQuaternion>
#include <functional>
#include <optional>

struct HeadPose {
    QPointF center;
    double focal;
    QQuaternion rotation;
    QVector3D translation; // Camera coordinates. The camera looks down the negative Z axis.

    QVector3D project(const QVector3D &point) const;
    QVector3D viewDirection(float x, float y) const;
};

std::optional<HeadPose> estimateHeadPose(const FacePoints &face, QSize frame);
// The pose from four landmarks alone, whatever source is set.
std::optional<HeadPose> fourPointHeadPose(const FacePoints &face, QSize frame);
// Another way to the pose, asked first by estimateHeadPose when set: the original's own head fit,
// where its files are there (headregressor.h). An empty answer falls back to the four points.
void setHeadPoseSource(std::function<std::optional<HeadPose>(const FacePoints &, QSize)> source);
// The same pose with the rotation given (from a Candide fit, say): only the
// head's place is solved for. Four landmarks say little about how far a head
// is tipped, since the height of a nose and a mouth differ from person to
// person; a rotation from many landmarks is steadier.
std::optional<HeadPose> headPoseWithRotation(const FacePoints &face, QSize frame, const QQuaternion &rotation);
