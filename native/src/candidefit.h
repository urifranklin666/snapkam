#pragma once

#include "candide.h"

#include <QList>
#include <QPointF>

// A Candide model fitted to a face's landmarks: where the head is and how it
// is turned, the person's proportions and their expression.
//
// The camera model is scaled orthographic: a model point p lands at
// translation + scale * (the first two rows of rotation) * p, with the
// picture's y pointing down. That is enough for pose and expression; it has
// no perspective, so it does not give the distance to the camera.
struct CandideFit {
    bool valid = false;
    double rotation[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}; // model to camera; camera x right, y up, z toward the viewer
    double scale = 0;      // picture pixels per model unit
    QPointF translation;   // where the model's origin lands in the picture
    QList<double> shape, animation; // unit weights
    // Degrees. Yaw is positive when the face turns toward the picture's right,
    // pitch when it tips up, roll when it tilts clockwise as seen in the picture.
    double yaw = 0, pitch = 0, roll = 0;
    double residual = 0; // RMS distance of the landmarks from their vertices, in model units
    QList<QPointF> vertices; // every model vertex in the picture
    // A model point in the picture.
    QPointF project(const QVector3D &point) const;
};

// Fits by alternating two least-squares steps: the pose for the current
// shape, then the unit weights for the current pose. `previous` (a fit of the
// same face in the frame before) starts the search and holds the shape units
// steady: a person's proportions do not change from frame to frame.
CandideFit fitCandide(const CandideModel &model, const QList<QPointF> &landmarks, const CandideFit *previous = nullptr);
