#pragma once

#include "retouch.h"
#include "facemesh.h"
#include "facewarp.h"
#include "headmesh.h"
#include "eyemesh.h"
#include <QImage>

struct VideoPass {
    enum class Kind { AnalogTv, Vhs };
    Kind kind;
    int order;
    float amount;
};

struct LensLook {
    QString name;
    QByteArray lookup;
};

struct LensSettings {
    int lookupOrder = -1;
    bool partialEffects = false;
    QList<VideoPass> videoPasses;
    QList<LensLook> looks;
    RetouchSettings retouch;
    QImage vignetteGain;
    QList<FaceLayer> faceLayers;
    FaceWarpSettings faceWarps;
    QList<HeadMeshInstance> headMeshes;
    QList<EyeMesh> eyeMeshes;
    QList<FaceProjection> faceProjections;
};

QImage prepareCameraFrame(const QImage &source, QSize size, bool cropToFill);
QImage vignetteGain(const QImage &texture, double opacity);
void applyVignette(QImage &frame, const QImage &gain);
void applyVideoPass(QImage &frame, const VideoPass &pass);
