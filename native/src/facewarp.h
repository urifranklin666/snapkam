#pragma once

#include "facemesh.h"
#include <QJsonArray>
#include <QString>
#include <array>

struct LiquifyPoint {
    // The four bindings first identified in the original's uniforms are placed on
    // landmarks; any other (`Other`) on the fitted face model, by `vertices` and `weights`.
    enum class Anchor { LeftEye, RightEye, Nose, Mouth, Other };
    int faceIndex;
    Anchor anchor;
    float radius;
    float coefficient;
    QString component = {}; // UID of the LiquifyVisual, for scripts that set its radius and intensity
    std::array<int, 3> vertices = {0, 0, 0}; // Candide vertices
    std::array<float, 3> weights = {0, 0, 0};
};

struct StretchControl {
    int landmark;
    QPointF delta;
};

struct FaceWarpSettings {
    QList<LiquifyPoint> liquify;
    std::array<QList<StretchControl>, 2> stretch;
    bool isEmpty() const { return liquify.isEmpty() && stretch[0].isEmpty() && stretch[1].isEmpty(); }
};

FaceWarpSettings readFaceWarps(const QJsonArray &records);
void applyFaceWarps(QImage &image, const QList<FacePoints> &faces, const FaceWarpSettings &settings);
