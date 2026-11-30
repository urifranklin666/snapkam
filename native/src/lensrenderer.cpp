#include "lensrenderer.h"
#include "platformpaths.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <limits>

bool LensRenderer::loadArchive(
    const QString &path, QString &error, const QString &faceModel, const QString &coreResources)
{
    if (engineFactory) {
        auto next = engineFactory(path, faceModel, coreResources, error);
        if (!next)
            return false;
        engine = std::move(next);
        archiveLoaded = true;
        faceStatus = engine->status();
        names.clear();
        looks.clear();
        return true;
    }
    LensSettings settings;
    ColorLut nextGrade;
    QList<Triangle> nextTriangles, nextMouthTriangles;
    QString nextFaceStatus;
    if (!nextGrade.loadArchive(path, error, &settings))
        return false;
    QStringList nextNames;
    QList<ColorLut> nextLooks;
    for (const auto &look : settings.looks) {
        ColorLut grade;
        if (!look.lookup.isEmpty() && !grade.loadArchivedTexture(look.lookup)) {
            error = QObject::tr("Could not decode a Lens look texture.");
            return false;
        }
        nextNames.append(look.name);
        nextLooks.append(std::move(grade));
    }
    if (!settings.faceLayers.isEmpty() || !settings.headMeshes.isEmpty() || !settings.eyeMeshes.isEmpty()
        || !settings.faceProjections.isEmpty() || !settings.faceWarps.isEmpty()) {
        const QString model = Paths::faceModel(faceModel);
        const QString core = Paths::coreResources(coreResources);
        if (QFile::exists(model) || !faceModel.isEmpty()) {
            if (!faceTrianglesFor(QDir(core).filePath("Landmarks"), false, nextTriangles)
                || !faceTrianglesFor(QDir(core).filePath("Landmarks"), true, nextMouthTriangles)) {
                error = QObject::tr("Could not load face triangulation from %1.").arg(core);
                return false;
            }
            if (!faceTracker.load(model, error))
                return false;
        } else {
            settings.faceLayers.clear();
            settings.faceWarps = { };
            settings.headMeshes.clear();
            settings.eyeMeshes.clear();
            settings.faceProjections.clear();
            nextFaceStatus = QObject::tr("Face effects require a 68-landmark model.");
            qWarning().noquote() << nextFaceStatus;
        }
    }
    colorLut = std::move(nextGrade);
    triangles = std::move(nextTriangles);
    mouthTriangles = std::move(nextMouthTriangles);
    faceLayers = std::move(settings.faceLayers);
    faceWarps = std::move(settings.faceWarps);
    headMeshes = std::move(settings.headMeshes);
    eyeMeshes = std::move(settings.eyeMeshes);
    faceProjections = std::move(settings.faceProjections);
    lookupOrder = settings.lookupOrder;
    videoPasses = std::move(settings.videoPasses);
    names = std::move(nextNames);
    looks = std::move(nextLooks);
    if (settings.partialEffects) {
        if (!nextFaceStatus.isEmpty())
            nextFaceStatus += '\n';
        nextFaceStatus += QObject::tr("Some effects in this Lens are unavailable in the native renderer.");
    }
    faceStatus = std::move(nextFaceStatus);
    retouchIntensity = settings.retouch.intensity;
    blurSize = settings.retouch.blurSize;
    archiveLoaded = true;
    vignette = { };
    if (!settings.vignetteGain.isNull())
        vignette = settings.vignetteGain.scaled(outputSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                       .convertToFormat(QImage::Format_Grayscale8);
    return true;
}

QImage LensRenderer::render(const QImage &image, double time, int look)
{
    QImage frame = prepareCameraFrame(image, outputSize, archiveLoaded);
    if (engine) {
        // A frame the engine cannot draw is shown as the plain camera frame.
        const QImage drawn = engine->render(frame, time);
        return drawn.isNull() ? frame : drawn;
    }
    QList<FacePoints> faces;
    if (!faceLayers.isEmpty() || !headMeshes.isEmpty() || !eyeMeshes.isEmpty() || !faceProjections.isEmpty()
        || !faceWarps.isEmpty()) {
        // Run detection at the original working size and draw effects at output resolution.
        const auto trackingFrame = frame.width() > 640
            ? frame.scaledToWidth(640, Qt::SmoothTransformation) : frame;
        faces = faceTracker.locate(trackingFrame);
        for (auto &face : faces)
            for (auto &point : face)
                point = { point.x() * frame.width() / trackingFrame.width(),
                          point.y() * frame.height() / trackingFrame.height() };
    }
    const QImage cameraFrame = faces.isEmpty() ? QImage { } : frame;
    applyRetouch(frame, retouchIntensity, blurSize);
    bool applyEarlyLookup = lookupOrder >= 0;
    auto videoPass = videoPasses.cbegin();
    const auto applyPostEffectsThrough = [&](int order) {
        while (true) {
            if (applyEarlyLookup && lookupOrder <= order &&
                (videoPass == videoPasses.cend() || lookupOrder <= videoPass->order)) {
                colorLut.apply(frame, colorIntensity);
                applyEarlyLookup = false;
            } else if (videoPass != videoPasses.cend() && videoPass->order <= order) {
                applyVideoPass(frame, *videoPass++);
            } else {
                break;
            }
        }
    };
    auto eye = eyeMeshes.cbegin();
    auto projection = faceProjections.cbegin();
    const auto drawAttachmentsThrough = [&](int order) {
        while (true) {
            if (eye != eyeMeshes.cend() && eye->order <= order &&
                (projection == faceProjections.cend() || eye->order <= projection->order)) {
                applyPostEffectsThrough(eye->order);
                if (eye->faceIndex < faces.size())
                    drawEyeMesh(frame, faces[eye->faceIndex], *eye);
                ++eye;
            } else if (projection != faceProjections.cend() && projection->order <= order) {
                applyPostEffectsThrough(projection->order);
                if (projection->faceIndex < faces.size())
                    drawFaceProjection(frame, faces[projection->faceIndex], triangles, *projection);
                ++projection;
            } else {
                break;
            }
        }
    };
    for (const auto &layer : faceLayers) {
        drawAttachmentsThrough(layer.order);
        applyPostEffectsThrough(layer.order);
        if (layer.faceIndex < faces.size())
            drawFaceLayer(frame, faces[layer.faceIndex], layer, layer.drawMouth ? mouthTriangles : triangles,
                cameraFrame);
    }
    drawAttachmentsThrough(std::numeric_limits<int>::max());
    applyPostEffectsThrough(std::numeric_limits<int>::max());
    applyFaceWarps(frame, faces, faceWarps);
    if (lookupOrder < 0)
        colorLut.apply(frame, colorIntensity);
    if (!faces.isEmpty())
        drawHeadMeshes(frame, faces, headMeshes, time);
    applyVignette(frame, vignette);
    if (look >= 0 && look < looks.size())
        looks[look].apply(frame, colorIntensity);
    return frame;
}
