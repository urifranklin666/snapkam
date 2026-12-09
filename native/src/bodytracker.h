#pragma once

#include "pipehelper.h"

#include <QImage>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVector3D>

#include <array>

// A person's pose from tools/pose_landmarks.py: MediaPipe's 33 joints, each in
// the picture (x, y from 0 to 1, z relative) and in metres in the model's own
// frame (hip centred, y up), with its visibility. Lenses with an
// ObjectTracking3D body asset are placed from this.
struct BodyPose {
    struct Joint {
        float x = 0, y = 0, z = 0, visibility = 0;
        QVector3D world;
    };
    bool valid = false;
    std::array<Joint, 33> joints{};
    // The joint's name, for the map to the Lens's own bones (see bodytrack.h).
    static const char *name(int joint);
};

// The helper process, started when the Lens needs a body. One frame at a time.
class BodyTracker {
public:
    bool start(const QString &program, const QStringList &arguments);
    bool started() const { return helper.started(); }
    bool ready(int waitMs = 0);
    // Runs the helper on `frame`; false when it could not answer.
    bool locate(const QImage &frame, BodyPose &pose);
    void stop() { helper.stop(); }

private:
    PipeHelper helper;
    int width = 0, height = 0;
};
