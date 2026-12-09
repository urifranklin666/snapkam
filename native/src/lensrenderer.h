#pragma once

#include "colorlut.h"
#include "facetracker.h"
#include "lenssound.h"
#include "lenshint.h"
#include "lensphoto.h"

#include <functional>
#include <memory>

// A whole-Lens engine that can stand in for the built-in CPU effects. main.cpp
// installs the GPU engine through LensRenderer::engineFactory, which keeps
// this class free of its dependencies.
struct LensEngine {
    virtual ~LensEngine() = default;
    // `frame` has the output size. Returns a null image when the frame could not be drawn.
    virtual QImage render(const QImage &frame, double time) = 0;
    // What the Lens means for the wearer's own screen (its preview output), when that
    // is a different target from the camera output; empty when they are the same.
    virtual QImage previewFrame() const { return {}; }
    virtual void resetTracking() = 0;
    // A tap on the picture at (x, y), each from 0 to 1, y from the top.
    virtual void tap(QPointF position) { Q_UNUSED(position); }
    // A raw touch: phase 0 starts, 1 moves, 2 ends, at (x, y) as for a tap.
    virtual void touch(QPointF position, int phase) { Q_UNUSED(position); Q_UNUSED(phase); }
    // Sounds the Lens's scripts asked for since the last call.
    virtual QList<LensSound> takeSounds() { return {}; }
    // Hint captions the Lens's scripts asked for since the last call.
    virtual QList<LensHint> takeHints() { return {}; }
    // Picture-picker requests, and telling the script a picture was chosen.
    virtual QList<LensPhotoRequest> takePhotos() { return {}; }
    virtual void imagePicked(const QString &texture) { Q_UNUSED(texture); }
    // Whether the Lens takes a picture from the user (ImagePicker), and the picture chosen.
    virtual bool needsPhoto() const { return false; }
    virtual void setPickedImage(const QString &texture, const QImage &image) { Q_UNUSED(texture); Q_UNUSED(image); }
    virtual QString status() const = 0;
};
using LensEngineFactory = std::function<std::unique_ptr<LensEngine>(
    const QString &archivePath, const QString &faceModel, const QString &coreResources, QString &error)>;

// Owns the per-stream state shared by camera, virtual output, and offline rendering.
class LensRenderer {
public:
    static constexpr QSize defaultOutputSize { 1280, 720 };

    explicit LensRenderer(QSize outputSize = defaultOutputSize)
        : outputSize(outputSize)
    {
    }
    bool loadArchive(
        const QString &path, QString &error, const QString &faceModel, const QString &coreResources);
    bool loadColorLut(const QString &path) { return colorLut.load(path); }
    bool loadColorMask(const QString &path) { return colorLut.loadMask(path, outputSize); }
    bool hasColorLut() const { return colorLut.available(); }
    QSize frameSize() const { return outputSize; }
    void resetTracking()
    {
        faceTracker.reset();
        if (engine)
            engine->resetTracking();
    }
    void tap(QPointF position)
    {
        if (engine)
            engine->tap(position);
    }
    void touch(QPointF position, int phase)
    {
        if (engine)
            engine->touch(position, phase);
    }
    QList<LensSound> takeSounds()
    {
        return engine ? engine->takeSounds() : QList<LensSound>();
    }
    QList<LensHint> takeHints()
    {
        return engine ? engine->takeHints() : QList<LensHint>();
    }
    QList<LensPhotoRequest> takePhotos()
    {
        return engine ? engine->takePhotos() : QList<LensPhotoRequest>();
    }
    void imagePicked(const QString &texture)
    {
        if (engine)
            engine->imagePicked(texture);
    }
    bool needsPhoto() const { return engine && engine->needsPhoto(); }
    void setPickedImage(const QString &texture, const QImage &image)
    {
        if (engine)
            engine->setPickedImage(texture, image);
    }
    // When set, loadArchive hands the Lens to this engine and the CPU effects are not used.
    static inline LensEngineFactory engineFactory;
    QImage render(const QImage &source, double time, int look = 0);
    QImage previewFrame() const { return engine ? engine->previewFrame() : QImage(); }
    QStringList lookNames() const { return names; }
    double colorIntensity = 1;
    double retouchIntensity = 0;
    QString faceStatus;

private:
    std::unique_ptr<LensEngine> engine;
    QSize outputSize;
    bool archiveLoaded = false;
    int lookupOrder = -1;
    QList<VideoPass> videoPasses;
    QStringList names;
    QList<ColorLut> looks;
    ColorLut colorLut;
    QSize blurSize;
    QImage vignette;
    FaceTracker faceTracker;
    QList<Triangle> triangles, mouthTriangles;
    QList<FaceLayer> faceLayers;
    FaceWarpSettings faceWarps;
    QList<HeadMeshInstance> headMeshes;
    QList<EyeMesh> eyeMeshes;
    QList<FaceProjection> faceProjections;
};
