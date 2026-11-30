#pragma once

#include "facemesh.h"
#include <QStringList>
#include <memory>

class FaceTracker {
public:
    FaceTracker();
    ~FaceTracker();
    bool load(const QString &path, QString &error);
    // Points are in `frame` pixels. With `searchWidth` below the frame's width,
    // the search for new faces runs on a copy scaled to that width (it is the
    // slow part); landmarks are always read from the frame itself.
    QList<FacePoints> locate(const QImage &frame, int searchWidth = 0);
    void reset();
    // Follow faces with the face mesh model served by this helper program
    // (tools/face_landmarks.py --serve) instead of the 68-point predictor. The
    // detector still finds faces. Takes effect once the helper has started;
    // until then, and if it fails, the predictor is used.
    void useLandmarkHelper(const QString &program, const QStringList &arguments);
    // With the mesh model, find faces with this helper program
    // (tools/face_detector.py --serve) instead of the dlib detector: it also
    // finds turned, small and dim faces. Falls back to dlib if it fails.
    void useFaceDetector(const QString &program, const QStringList &arguments);
    // Waits up to `waitMs` for the helper. True when it is in use.
    bool landmarkHelperReady(int waitMs = 0);
    // The mesh model's 468 raw points for each face being followed, in frame
    // pixels. For calibrating how landmarks are taken from them.
    QList<QList<QPointF>> meshPoints() const;
    // Counts since load, for judging the tracking on a live camera.
    QString summary() const;
    // What happened to faces since the last call (found, dropped, corrected,
    // refused), one line each. At most 200 are kept.
    QStringList takeEvents();

private:
    struct State;
    std::unique_ptr<State> state;
};
