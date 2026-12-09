#include "densefacemesh.h"
#include "facepointmask.h"
#include "hairhide.h"
#include "baldhead.h"
#include "scriptmodel.h"
#include "facetexture.h"
#include "gpulensrenderer.h"
#include "platformpaths.h"
#include "prefabrecords.h"
#include "faceinset.h"

#include "facestretch.h"
#include "ownexpressions.h"
#include "headpose.h"
#include "headregressor.h"
#include "ownmeshv3.h"
#include "trackedfacemesh.h"

#include "lensarchive.h"
#include "scenerecords.h"

#include <QPainter>
#include <QPolygonF>
#include <QDir>
#include <QFile>
#include <QElapsedTimer>
#include <QMap>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unistd.h>

namespace {
// Degrees about the head's x axis added to the Candide fit's rotation when it
// is used to place head-bound objects (SNAPCAM_HEAD_CANDIDE). By the shared
// anchor points the model's axes and the head binding's differ by about 2
// degrees; the fit itself reads about 24 degrees too far down, because it can
// shorten a face only by tipping it. -25 makes it agree with the four-point
// pose on two faces. SNAPCAM_HEAD_PITCH overrides it.
const float headPitchOffset = -25;
// Vertical field of view of the tracking camera, in degrees: the head pose's
// focal length is 368.118/360 frame heights (see headpose.cpp).
const float deviceFieldOfView = 52.1136f;
// From the Candide model's units to the head binding's centimetres: the scale
// and offset that take the model's eye points to where the head pose has them
// (see "Glasses too high on the user's face" in native/lens-engine.md). The
// two sets of axes differ by about 2 degrees, which is left out.
// With the original's own head fit (headregressor.h) they are the client's: 10.4, and the head's
// middle 7.5 below and 9 behind the model's origin.
// Where a head is in our face basis's frame (ownfacefit.h): how much nearer a head is than the
// basis's size says, the head's middle (centimetres) and the head's directions (degrees, as
// QQuaternion::fromEulerAngles takes them). FITTED to the original's own head fit on the same faces
// (176 faces from local recordings and four stills, 34 to 122 cm away: tools/head_basis_frame.py;
// left over 0.3 cm sideways, 1.8 cm in depth, about a degree a direction). Constants of the two
// models' frames, not of a face. SNAPCAM_BASIS_FRAME="scale,x,y,z,rx,ry,rz" overrides, for fitting.
const std::array<double, 7> &basisFrame()
{
    static const std::array<double, 7> placing = [] {
        std::array<double, 7> values{0.8962, -0.235, -7.933, -4.463, -7.844, 1.917, 0.819};
        const QStringList parts = qEnvironmentVariable("SNAPCAM_BASIS_FRAME").split(',', Qt::SkipEmptyParts);
        for (qsizetype i = 0; i < parts.size() && i < 7; ++i)
            values[size_t(i)] = parts[i].toDouble();
        return values;
    }();
    return placing;
}
float candideToHeadScale = 9.885f;
QVector3D candideToHeadOffset(0, 7.537f, 9.293f);
// An eyeball's radius and an iris's, in centimetres: the eyeball's from where the client's own
// eyeball middles sit behind the face mesh's eye patches (1.3), the iris's a usual human one.
const float eyeballRadius = 1.25f, irisRadius = 0.6f;
// Lip gap, in Candide units, that is not yet a jaw opening (see where it is used). Fitted again on 2 Dec with
// the face's points settled before they are first reported (0.069 before, fitted on points still settling).
const double jawDeadZone = 0.0802;
// How much further the lower lip's attachment point goes than the lips are seen to part (fitted with the dead zone:
// see "How far the jaw is open" in lens-engine.md).
const double jawGain = 7.0;
// The face mesh's texture layout against the face-mask one (see trackedfacemesh.h).
// Read off two Lens textures made for the face mesh: their eyes are 0.275
// apart at v = 0.34 and their mouth at v = 0.65, where the face-mask layout
// has 0.437, 0.475 and 0.77.
const FaceLayout faceMeshLayout{0.63f, 1.05f, 0.0f, -0.134f};
}

GpuLensRenderer::GpuLensRenderer() = default;
GpuLensRenderer::~GpuLensRenderer() = default;

// Runs a script host call on its own thread and waits for it up to the time
// limit. Everything `call` uses must be captured by value: after a timeout the
// thread is left running and this object goes on without it.
bool GpuLensRenderer::guarded(const std::function<bool(QString &)> &call, QString &error)
{
    struct State {
        std::mutex mutex;
        std::condition_variable finished;
        bool done = false, ok = false;
        QString error;
    };
    const auto state = std::make_shared<State>();
    std::thread worker([state, call] {
        QString problem;
        const bool ok = call(problem);
        const std::lock_guard<std::mutex> lock(state->mutex);
        state->ok = ok;
        state->error = problem;
        state->done = true;
        state->finished.notify_all();
    });
    std::unique_lock<std::mutex> lock(state->mutex);
    if (state->finished.wait_for(lock, std::chrono::milliseconds(options.scriptTimeoutMs), [&] { return state->done; })) {
        lock.unlock();
        worker.join();
        error = state->error;
        return state->ok;
    }
    lock.unlock();
    if (options.endProcessOnScriptTimeout) {
        static const char message[] = "A Lens script did not finish within its time limit.\n";
        (void)!write(2, message, sizeof message - 1);
        _exit(4);
    }
    worker.detach();
    host.reset();
    scriptProblem = QStringLiteral("A Lens script did not finish in time; scripts are off for this Lens.");
    error = scriptProblem;
    return false;
}

bool GpuLensRenderer::load(const QByteArray &archiveBytes, const GpuLensOptions &settings, double time, QString &error)
{
    archive = archiveBytes;
    // Materials that take the user's picture, and Lenses that track a body, are
    // named once in the scene.
    const QByteArray sceneForFeatures = archiveMember(archive, "scene.scn", 16 * 1024 * 1024);
    imagePicker = sceneForFeatures.contains("ImagePickerTextureProvider");
    bodyNeeded = sceneForFeatures.contains("Asset.BodyTrackingAsset") || sceneForFeatures.contains("Component.ObjectTracking3D") ||
                 sceneForFeatures.contains("Asset.HandTrackingAsset");
    options = settings;
    resolved = false;
    resolveCache = {};
    resolvedLists.clear();
    faceDetectors.clear();
    faceEventQueue.clear();
    trackedHeads.clear();
    trackedPoints.clear();
    trackedFaces.reset();
    scriptState = {};
    scriptProblem.clear();
    if (baldJob.valid())
        baldJob.wait();
    baldJob = {};
    if (scriptModelJob.valid())
        scriptModelJob.wait();
    scriptModelJob = {};
    scriptModelAnswers = {};
    scriptModelProblems.clear();
    baldAnswers.clear();
    baldModel = std::make_shared<dnn::Model>();
    scriptModels.clear();
    modelNumbers.clear();
    baldModelProblem.clear();
    baldModelRead = false;
    baldMade = {};
    host.reset();
    if (!runner.init(QDir(options.coreResources).filePath("scenarium"), error))
        return false;
    trackFaces = !options.faceModel.isEmpty();
    if (trackFaces) {
        const QDir landmarks(QDir(options.coreResources).filePath("Landmarks"));
        if (!tracker.load(options.faceModel, error) ||
            !faceTrianglesFor(landmarks.path(), false, faceTriangles) ||
            !faceTrianglesFor(landmarks.path(), true, mouthTriangles)) {
            error = QStringLiteral("Face tracking: %1")
                        .arg(error.isEmpty() ? QStringLiteral("could not read the face triangle lists.") : error);
            return false;
        }
        // The original's face model gives the head's rotation for 3D objects. Without it four landmarks do.
        QString candideError;
        loadCandide(QDir(options.coreResources).filePath("Candide/candide3reduce14AU"), candide, candideError);
        // The face mesh, for Lenses that draw on the tracked face. Our own
        // (TrackingData/Mesh_V3/OwnFaceMesh.bin, ownmeshv3.h) is used when the
        // chosen bundle has it; otherwise the original's model and fitter,
        // looked for in the chosen bundle and then in a local Snap Camera
        // bundle. SNAPCAM_FACE_STANDIN=1 keeps the stand-in built from the
        // tracked points, for comparing the two.
        QString faceMeshError;
        ownBasis = {};
        poseFromBasis = false;
        ownStates.clear();
        ownFits.clear();
        basisPoses->clear();
        eyeballs = {};
        const bool standIn = qEnvironmentVariableIntValue("SNAPCAM_FACE_STANDIN");
        QString faceBundle = options.coreResources;
        bool faceLoaded = false;
        if (!standIn) {
            QFile ownFile(QDir(options.coreResources).filePath("TrackingData/Mesh_V3/OwnFaceMesh.bin"));
            if (ownFile.open(QIODevice::ReadOnly) && ownFile.size() < 64 * 1024 * 1024) {
                QString ownError;
                if (readOwnFaceMesh(ownFile.readAll(), faceMeshModel, ownBasis, eyeballs, ownError)) {
                    faceLoaded = true;
                    fprintf(stderr, "face mesh model: our own %s\n", qPrintable(QDir::cleanPath(ownFile.fileName())));
                } else {
                    fprintf(stderr, "face mesh model: %s\n", qPrintable(ownError));
                }
            }
        }
        if (!standIn && !faceLoaded) {
            // SNAPCAM_ORIGINAL_FILES=0 keeps to the chosen bundle: what a machine without the original has.
            if (qEnvironmentVariable("SNAPCAM_ORIGINAL_FILES", "1") != "0" &&
                !QFile::exists(QDir(faceBundle).filePath("TrackingData/Mesh_V3/FaceMeshModel.bin"))) {
                const QStringList candidates{Paths::installRoot() + "/Snap Camera/CoreResources.bundle",
                                             Paths::bundledRuntime() + "/app/CoreResources.bundle",
                                             Paths::userRuntime() + "/app/CoreResources.bundle"};
                for (const QString &candidate : candidates)
                    if (QFile::exists(QDir(candidate).filePath("TrackingData/Mesh_V3/FaceMeshModel.bin"))) {
                        faceBundle = candidate;
                        break;
                    }
            }
            faceLoaded = loadFaceMesh(faceBundle, faceMeshModel, faceFitter, faceMeshError);
            if (faceLoaded)
                fprintf(stderr, "face mesh model: %s\n", qPrintable(QDir::cleanPath(faceBundle)));
        }
        if (!faceLoaded) {
            faceMeshModel = {};
            faceFitter = {};
        }
        // The head and landmark networks beside the face mesh: the chosen bundle
        // first, then a local Snap Camera bundle, as the mesh itself was. They
        // are independent of it, so our own mesh keeps the original's where it is.
        const auto trackingFile = [&](const QString &name) {
            const QString listed = QDir(options.coreResources).filePath(name);
            if (QFile::exists(listed) || qEnvironmentVariable("SNAPCAM_ORIGINAL_FILES", "1") == "0")
                return listed;
            const QStringList candidates{Paths::installRoot() + "/Snap Camera/CoreResources.bundle",
                                         Paths::bundledRuntime() + "/app/CoreResources.bundle",
                                         Paths::userRuntime() + "/app/CoreResources.bundle"};
            for (const QString &candidate : candidates)
                if (QFile::exists(QDir(candidate).filePath(name)))
                    return QDir(candidate).filePath(name);
            return listed;
        };
        // Without those files: the mesh our own tracker follows, when the bundle folder has its layout
        // (densefacemesh.h). It is used only while that tracker is the one following the face.
        denseFace = {};
        if (faceMeshModel.isEmpty()) {
            QString denseError;
            const QString faceMesh = options.faceMeshPath.isEmpty()
                                         ? QDir(options.coreResources).filePath("FaceMesh/face_mesh_uv.obj")
                                         : options.faceMeshPath;
            if (loadDenseFaceMesh(faceMesh, denseFace, denseError)) {
                const QString patches = options.facePatchesPath.isEmpty()
                                            ? QDir(options.coreResources).filePath("FaceMesh/face_mesh_patches.obj")
                                            : options.facePatchesPath;
                loadDenseFacePatches(patches, denseFace, denseError);
            }
        }
        // The original's head fit, where its files are: the pose of every head then comes from it.
        // SNAPCAM_HEAD_FIT=own keeps the four-point pose; SNAPCAM_HEAD_FRAME scales the frame the
        // landmarks are handed over in, for measuring.
        setHeadPoseSource({});
        poseFromRegressor = false;
        candideToHeadScale = 9.885f;
        candideToHeadOffset = QVector3D(0, 7.537f, 9.293f);
        headRegressor = {};
        QFile perspectiveFile(trackingFile("TrackingData/CandidePespectiveRegressor.bin"));
        QFile orthographicFile(trackingFile("TrackingData/CandideRegressor.bin"));
        QString regressorError;
        // Our own head fit (TrackingData/OwnHeadFit.bin in the chosen bundle, or the file
        // SNAPCAM_OWN_HEAD_FIT names) stands in where the original's files are not there;
        // SNAPCAM_HEAD_FIT=ours takes it even beside them.
        const QString wantedFit = qEnvironmentVariable("SNAPCAM_HEAD_FIT");
        const char *fitSource = nullptr;
        if (wantedFit != "own" && wantedFit != "ours" && perspectiveFile.open(QIODevice::ReadOnly) && orthographicFile.open(QIODevice::ReadOnly) &&
            readHeadRegressor(perspectiveFile.readAll(), orthographicFile.readAll(), headRegressor, regressorError))
            fitSource = "the original's regressor";
        if (!fitSource && wantedFit != "own") {
            QFile ownFit(qEnvironmentVariableIsSet("SNAPCAM_OWN_HEAD_FIT") ? qEnvironmentVariable("SNAPCAM_OWN_HEAD_FIT")
                                                                           : QDir(options.coreResources).filePath("TrackingData/OwnHeadFit.bin"));
            if (ownFit.open(QIODevice::ReadOnly) && ownFit.size() < 16 * 1024 * 1024) {
                if (readOwnHeadFit(ownFit.readAll(), candide, headRegressor, regressorError))
                    fitSource = "our own network";
                else
                    fprintf(stderr, "head fit: %s\n", qPrintable(regressorError));
            }
        }
        if (fitSource) {
            candideToHeadScale = 10.4f;
            candideToHeadOffset = QVector3D(0, 7.5f, 9.0f);
            poseFromRegressor = true;
            const HeadRegressor regressor = headRegressor;
            setHeadPoseSource([regressor](const FacePoints &face, QSize size) -> std::optional<HeadPose> {
                static const double frameScale = qEnvironmentVariable("SNAPCAM_HEAD_FRAME", "1").toDouble();
                const RegressedHead head = regressHead(regressor, QList<QPointF>(face.begin(), face.begin() + 68), size, frameScale);
                if (!head.valid)
                    return std::nullopt;
                float values[9];
                for (int row = 0; row < 3; ++row)
                    for (int column = 0; column < 3; ++column)
                        values[row * 3 + column] = float(head.rotation[row][column]);
                HeadPose pose{{size.width() * .5, size.height() * .5}, head.focal, QQuaternion::fromRotationMatrix(QMatrix3x3(values)), {}};
                // The head's middle, from the model's origin.
                pose.translation = head.translation * candideToHeadScale - pose.rotation.rotatedVector(candideToHeadOffset);
                return pose;
            });
            fprintf(stderr, "head fit: %s\n", fitSource);
        }
        // Our own landmark map (TrackingData/OwnLandmarks.bin in the chosen bundle, or the file
        // SNAPCAM_OWN_LANDMARKS names): the tracker's face points then come by it and not by the
        // one-picture table. SNAPCAM_LANDMARK_MAP=table keeps the table.
        {
            QFile mapFile(qEnvironmentVariableIsSet("SNAPCAM_OWN_LANDMARKS") ? qEnvironmentVariable("SNAPCAM_OWN_LANDMARKS")
                                                                            : QDir(options.coreResources).filePath("TrackingData/OwnLandmarks.bin"));
            QString mapError;
            QByteArray mapData;
            if (qEnvironmentVariable("SNAPCAM_LANDMARK_MAP") != "table" && mapFile.open(QIODevice::ReadOnly) && mapFile.size() < 16 * 1024 * 1024)
                mapData = mapFile.readAll();
            if (tracker.useOwnLandmarkMap(mapData, mapError) && !mapData.isEmpty())
                fprintf(stderr, "landmarks: our own map from the mesh\n");
            else if (!mapError.isEmpty())
                fprintf(stderr, "landmarks: %s\n", qPrintable(mapError));
        }
        // The original's landmark stage, where its file is: the 68 landmarks are then its own.
        // SNAPCAM_LANDMARKS=own keeps the tracker's.
        {
            QFile landmarkFile(trackingFile("TrackingData/FaceRegressor.bin"));
            QString landmarkError;
            QByteArray landmarkData;
            if (qEnvironmentVariable("SNAPCAM_LANDMARKS") != "own" && landmarkFile.open(QIODevice::ReadOnly))
                landmarkData = landmarkFile.readAll();
            if (tracker.useClientLandmarks(landmarkData, landmarkError) && !landmarkData.isEmpty())
                fprintf(stderr, "landmarks: the original's network\n");
            else if (!landmarkError.isEmpty())
                fprintf(stderr, "landmarks: %s\n", qPrintable(landmarkError));
        }
        // Our own face basis: our own mesh's (above), or `FaceMesh/face_basis.bin`
        // in the chosen bundle (`SNAPCAM_FACE_BASIS` names another file).
        // SNAPCAM_HEAD_FIT=basis takes the head's pose from it.
        poseFromBasis = false;
        ownStates.clear();
        ownFits.clear();
        basisPoses->clear();
        {
            if (ownBasis.isEmpty() || qEnvironmentVariableIsSet("SNAPCAM_FACE_BASIS")) {
                QFile basisFile(qEnvironmentVariableIsSet("SNAPCAM_FACE_BASIS") ? qEnvironmentVariable("SNAPCAM_FACE_BASIS")
                                                                                : QDir(options.coreResources).filePath("FaceMesh/face_basis.bin"));
                QString basisError;
                if (basisFile.open(QIODevice::ReadOnly) && basisFile.size() < 64 * 1024 * 1024 &&
                    !readOwnFaceBasis(basisFile.readAll(), ownBasis, basisError))
                    fprintf(stderr, "face basis: %s\n", qPrintable(basisError));
            }
            const QString wanted = qEnvironmentVariable("SNAPCAM_HEAD_FIT");
            if (!ownBasis.isEmpty() && wanted == "basis") {
                poseFromBasis = true;
                poseFromRegressor = false;
                // The pose is laid on the original's head (see the frame below), so the model's
                // scale and offset to head space are the client's, as with its own fit.
                candideToHeadScale = 10.4f;
                candideToHeadOffset = QVector3D(0, 7.5f, 9.0f);
                const auto poses = basisPoses;
                setHeadPoseSource([poses](const FacePoints &face, QSize) -> std::optional<HeadPose> {
                    for (const auto &known : std::as_const(*poses))
                        if (known.first == face[0])
                            return known.second;
                    if (qEnvironmentVariableIsSet("SNAPCAM_HEAD_COMPARE"))
                        fprintf(stderr, "headcmp miss: %d poses, asked %.3f %.3f, have %.3f %.3f\n", int(poses->size()), face[0].x(), face[0].y(),
                                poses->isEmpty() ? 0.0 : poses->first().first.x(), poses->isEmpty() ? 0.0 : poses->first().first.y());
                    return std::nullopt;
                });
                fprintf(stderr, "head fit: our own face basis\n");
            }
            // The Candide model's vertices on the basis's face, for the points of a fitted face.
            candideOnBasis.clear();
            if (poseFromBasis && !candide.isEmpty()) {
                const std::array<double, 7> &placing = basisFrame();
                const QQuaternion frameTurn = QQuaternion::fromEulerAngles(float(placing[4]), float(placing[5]), float(placing[6]));
                const QVector3D middle{float(placing[1]), float(placing[2]), float(placing[3])};
                const auto mean = [&](int point) {
                    return QVector3D(ownBasis.mean[size_t(point) * 3], ownBasis.mean[size_t(point) * 3 + 1], ownBasis.mean[size_t(point) * 3 + 2]);
                };
                for (const QVector3D &vertex : std::as_const(candide.vertices)) {
                    // Head space to the basis's: see basisCandide below for the way back.
                    const QVector3D inHead = vertex * candideToHeadScale + candideToHeadOffset;
                    const QVector3D inBasis = (frameTurn.rotatedVector(inHead) + middle) / float(placing[0]);
                    std::array<std::pair<float, int>, 3> nearest{{{1e30f, 0}, {1e30f, 0}, {1e30f, 0}}};
                    for (int point = 0; point < ownBasis.points; ++point) {
                        const float distance = (mean(point) - inBasis).lengthSquared();
                        if (distance < nearest[2].first) {
                            nearest[2] = {distance, point};
                            std::sort(nearest.begin(), nearest.end());
                        }
                    }
                    BasisPlace place;
                    float total = 0;
                    for (int k = 0; k < 3; ++k) {
                        place.points[size_t(k)] = nearest[size_t(k)].second;
                        place.weights[size_t(k)] = 1.f / (std::sqrt(nearest[size_t(k)].first) + 0.05f);
                        total += place.weights[size_t(k)];
                    }
                    QVector3D at;
                    for (int k = 0; k < 3; ++k) {
                        place.weights[size_t(k)] /= total;
                        at += mean(place.points[size_t(k)]) * place.weights[size_t(k)];
                    }
                    place.rest = inBasis - at;
                    candideOnBasis.append(place);
                }
            }
        }
        // The original's eyeball middles, where its face mesh is the one in use;
        // our own mesh brings its own.
        QFile eyeballFile(QDir(faceBundle).filePath("TrackingData/Mesh_V3/EyeballsFitter.bin"));
        if (!faceMeshModel.isEmpty() && !faceMeshModel.own && eyeballFile.open(QIODevice::ReadOnly))
            readEyeballCentres(eyeballFile.readAll(), eyeballs, faceMeshError);
        headFits.clear();
        if (!options.landmarkProgram.isEmpty())
            tracker.useLandmarkHelper(options.landmarkProgram, options.landmarkArguments);
        if (!options.landmarkProgram.isEmpty() && options.landmarkWaitMs > 0)
            tracker.landmarkHelperReady(options.landmarkWaitMs);
        if (!options.landmarkProgram.isEmpty() && !options.detectorProgram.isEmpty())
            tracker.useFaceDetector(options.detectorProgram, options.detectorArguments);
        if (bodyNeeded && !options.bodyProgram.isEmpty()) {
            bodyTracker.start(options.bodyProgram, options.bodyArguments);
            if (options.bodyWaitMs > 0)
                bodyTracker.ready(options.bodyWaitMs);
            fprintf(stderr, "body tracking: %s\n", bodyTracker.started() ? "helper started" : "helper not started");
        }
    }
    if (options.runScripts) {
        QString sceneError;
        const QByteArray sceneFile = archiveMember(archive, "scene.scn", 16 * 1024 * 1024);
        const QJsonObject sceneTree = decodeSceneRecords(sceneFile, sceneError);
        // The scripts are told what each prefab holds, so that instantiate can copy it.
        const auto records = withPrefabObjects(sceneTree.value("records").toArray(), sceneFile, sceneTree.value("recordEnd").toInteger(-1));
        host = std::make_shared<LensScriptHost>();
        const auto bytes = archive;
        const auto call = [scripts = host, records, bytes, time](QString &problem) {
            return scripts->start(
                records,
                [bytes](const QString &path) {
                    QStringList parts;
                    for (const QString &part : path.split('/', Qt::SkipEmptyParts)) {
                        if (part == ".")
                            continue;
                        if (part == "..") {
                            if (!parts.isEmpty())
                                parts.removeLast();
                            continue;
                        }
                        parts.append(part);
                    }
                    return archiveMember(bytes, parts.join('/').toUtf8(), 8 * 1024 * 1024);
                },
                time, problem);
        };
        if (!guarded(call, error)) {
            if (!host) // timed out: go on without scripts
                error.clear();
            else
                return false;
        } else {
            scriptState = host->result();
        }
    }
    runner.release();
    return true;
}

// Advances the scripts one frame and brings `draws` up to date for `time`.
bool GpuLensRenderer::prepare(double time, QString &error)
{
    QElapsedTimer clock;
    clock.start();
    QList<QPointF> waiting;
    QList<std::pair<QPointF, int>> waitingTouches;
    {
        const std::lock_guard<std::mutex> lock(tapMutex);
        waiting.swap(taps);
        waitingTouches.swap(touches);
    }
    for (const auto &[position, phase] : std::as_const(waitingTouches)) {
        if (!host)
            break;
        const auto call = [scripts = host, position, phase](QString &problem) {
            return scripts->touch(phase, position.x(), position.y(), problem);
        };
        if (guarded(call, error))
            scriptState = host->result();
        else if (host)
            return false;
        else
            error.clear();
    }
    for (const QPointF &position : std::as_const(waiting)) {
        if (!host)
            break;
        const auto touch = [scripts = host, position](QString &problem) { return scripts->tap(position.x(), position.y(), problem); };
        if (guarded(touch, error))
            scriptState = host->result();
        else if (host)
            return false;
        else
            error.clear();
    }
    if (host && !trackedHeads.isEmpty()) {
        const auto give = [scripts = host, places = trackedHeads, points = trackedPoints](QString &problem) {
            return scripts->setTracked(places, problem, points);
        };
        if (guarded(give, error))
            scriptState = host->result();
        else if (host)
            return false;
        else
            error.clear();
    }
    if (host && !modelNumbers.isEmpty()) {
        const auto give = [scripts = host, numbers = modelNumbers](QString &problem) { return scripts->setModelOutputs(numbers, problem); };
        if (guarded(give, error))
            scriptState = host->result();
        else if (host)
            return false;
        else
            error.clear();
    }
    if (host && trackedFaces) {
        const auto give = [scripts = host, found = *trackedFaces](QString &problem) { return scripts->setFaces(found, problem); };
        if (guarded(give, error))
            scriptState = host->result();
        else if (host)
            return false;
        else
            error.clear();
    }
    const auto queued = std::exchange(faceEventQueue, {});
    for (const auto &event : queued) {
        if (!host)
            break;
        const auto send = [scripts = host, event](QString &problem) { return scripts->faceEvent(event.first, event.second, problem); };
        if (guarded(send, error))
            scriptState = host->result();
        else if (host)
            return false;
        else
            error.clear();
    }
    if (host) {
        // The time since the frame before, as scripts that count frames a second see it; a
        // thirtieth for the first frame and wherever time stood still or ran backward.
        const double step = lastScriptTime >= 0 && time > lastScriptTime ? std::min(time - lastScriptTime, 1.0) : 1.0 / 30;
        lastScriptTime = time;
        const auto call = [scripts = host, time, step](QString &problem) { return scripts->update(time, step, problem); };
        if (guarded(call, error))
            scriptState = host->result();
        else if (host)
            return false;
        else
            error.clear();
    }
    drainAudio();
    {
        QList<QString> picked;
        {
            const std::lock_guard<std::mutex> lock(soundMutex);
            picked.swap(pickedPhotos);
        }
        for (const QString &texture : std::as_const(picked)) {
            const auto tell = [scripts = host, texture](QString &problem) { return scripts->imagePicked(texture, problem); };
            if (guarded(tell, error))
                scriptState = host->result();
            else if (host)
                return false;
            else
                error.clear();
        }
    }
    scriptMs = clock.nsecsElapsed() / 1e6;
    clock.restart();
    const auto enabled = scriptEnabledStates(scriptState);
    const auto masks = scriptCameraMasks(scriptState);
    const LensSceneWrites sceneWrites = scriptSceneWrites(scriptState);
    // Decoding the archive is the slow part, so it is only redone when the
    // scene itself changes: animated textures, or scripts toggling visuals.
    // Lists resolved before are kept, keyed by what a resolve depends on: an
    // animated Lens returns to the same frames of its textures every loop.
    // SNAPCAM_NO_RESOLVE_CACHE=1 resolves afresh, for comparing.
    static const bool keepLists = !qEnvironmentVariableIntValue("SNAPCAM_NO_RESOLVE_CACHE");
    const QList<int> animation = resolved && base.animated ? lensAnimationState(resolveCache, time) : QList<int>();
    const int picked = imagePickerVersion();
    const bool pickedChanged = picked != resolvedPicked;
    if (pickedChanged)
        resolvedLists.clear();
    if (!resolved || pickedChanged || base.animated || enabled != resolvedEnabled || masks != resolvedMasks || sceneWrites != resolvedWrites) {
        qsizetype found = -1;
        for (qsizetype i = 0; keepLists && resolved && !pickedChanged && i < resolvedLists.size(); ++i)
            if (resolvedLists[i].animation == animation && resolvedLists[i].enabled == enabled && resolvedLists[i].masks == masks &&
                resolvedLists[i].writes == sceneWrites) {
                found = i;
                break;
            }
        if (found >= 0) {
            resolvedLists.move(found, 0);
            base = resolvedLists.first().draws;
        } else {
            if (!resolveLensDraws(archive, base, error, time, enabled, masks, &resolveCache, sceneWrites))
                return false;
            // The state is taken again: this resolve may have met textures the last did not.
            resolvedLists.prepend({enabled, masks, sceneWrites, base.animated ? lensAnimationState(resolveCache, time) : QList<int>(), base});
            while (resolvedLists.size() > 64)
                resolvedLists.removeLast();
        }
        resolved = true;
        resolvedPicked = picked;
        resolvedEnabled = enabled;
        resolvedMasks = masks;
        resolvedWrites = sceneWrites;
    }
    draws = base;
    resolveMs = clock.nsecsElapsed() / 1e6;
    applyScriptWrites(scriptState, draws);
    assigned = 0;
    const auto apply = [&](const QString &material, QList<GpuPass> &passes) {
        for (const auto &assignment : std::as_const(options.assignments))
            for (auto &pass : passes)
                for (auto &uniform : pass.uniforms)
                    if (material == assignment.material && uniform.name == assignment.property &&
                        uniform.values.size() == assignment.values.size()) {
                        uniform.values = assignment.values;
                        ++assigned;
                    }
    };
    if (!options.assignments.isEmpty()) {
        for (auto &effects : draws.postEffects)
            for (auto &effect : effects)
                apply(effect.material, effect.passes);
        for (auto &effects : draws.faceEffects)
            for (auto &effect : effects)
                apply(effect.material, effect.passes);
        for (auto &effects : draws.imageEffects)
            for (auto &effect : effects)
                apply(effect.material, effect.passes);
    }
    return true;
}

FaceMeshFit GpuLensRenderer::faceMeshFitFor(int index, const FacePoints &points, QSize frame, double focal) const
{
    if (faceMeshModel.own) {
        if (index >= 0 && index < ownFits.size() && ownFits[index].valid)
            return ownFaceMeshFit(faceMeshModel, ownFits[index]);
        return FaceMeshFit();
    }
    return fitFaceMesh(faceMeshModel, faceFitter, QList<QPointF>(points.begin(), points.begin() + 68), frame, focal);
}

QStringList GpuLensRenderer::maskKinds() const
{
    QStringList kinds;
    if (draws.hidesHair)
        kinds.append("hair");
    for (const auto &step : draws.plan.cameras)
        if (!step.mask.isEmpty() && !kinds.contains(step.maskKind))
            kinds.append(step.maskKind);
    for (const QString &kind : draws.segmentationKinds)
        if (!kinds.contains(kind))
            kinds.append(kind);
    return kinds;
}

namespace {
QString soundMember(const QString &path)
{
    QStringList parts;
    for (const QString &part : path.split('/', Qt::SkipEmptyParts)) {
        if (part == ".")
            continue;
        if (part == "..") {
            if (!parts.isEmpty())
                parts.removeLast();
            continue;
        }
        parts.append(part);
    }
    return parts.join('/');
}
} // namespace

void GpuLensRenderer::setPickedImage(const QString &texture, const QImage &image)
{
    setImagePickerImage(texture, image);
}

void GpuLensRenderer::imagePicked(const QString &texture)
{
    const std::lock_guard<std::mutex> lock(soundMutex);
    pickedPhotos.append(texture);
}

void GpuLensRenderer::drainAudio()
{
    if (!host)
        return;
    const QList<LensAudioAction> actions = host->takeAudio();
    const QList<LensHint> hintActions = host->takeHints();
    const QList<LensPhotoRequest> photoActions = host->takePhotos();
    if (actions.isEmpty() && hintActions.isEmpty() && photoActions.isEmpty())
        return;
    QList<LensSound> fresh;
    for (const LensAudioAction &action : actions) {
        LensSound sound{action.component, action.path, action.action, action.volume, action.loop, {}};
        if (sound.action == "play" && !sound.path.isEmpty()) {
            if (!soundTracks.contains(sound.path))
                soundTracks.insert(sound.path, archiveMember(archive, soundMember(sound.path).toUtf8(), 64 * 1024 * 1024));
            sound.data = soundTracks.value(sound.path);
        }
        fresh.append(sound);
    }
    if (qEnvironmentVariableIsSet("SNAPCAM_DEBUG_HINTS"))
        for (const LensHint &hint : hintActions)
            fprintf(stderr, "hint: %s %s %.2f\n", qPrintable(hint.action), qPrintable(hint.id), hint.seconds);
    const std::lock_guard<std::mutex> lock(soundMutex);
    sounds.append(fresh);
    hints.append(hintActions);
    photos.append(photoActions);
}

QList<LensSound> GpuLensRenderer::takeSounds()
{
    QList<LensSound> out;
    const std::lock_guard<std::mutex> lock(soundMutex);
    out.swap(sounds);
    return out;
}

QList<LensHint> GpuLensRenderer::takeHints()
{
    QList<LensHint> out;
    const std::lock_guard<std::mutex> lock(soundMutex);
    out.swap(hints);
    return out;
}

QList<LensPhotoRequest> GpuLensRenderer::takePhotos()
{
    QList<LensPhotoRequest> out;
    const std::lock_guard<std::mutex> lock(soundMutex);
    out.swap(photos);
    return out;
}

void GpuLensRenderer::touch(QPointF position, int phase)
{
    const std::lock_guard<std::mutex> lock(tapMutex);
    touches.append({position, phase});
}

void GpuLensRenderer::tap(QPointF position)
{
    const std::lock_guard<std::mutex> lock(tapMutex);
    if (taps.size() < 16)
        taps.append(position);
}

void GpuLensRenderer::resetTracking()
{
    tracker.reset();
}

QImage GpuLensRenderer::render(const QImage &frame, double time, GpuLensReport *report, QString &error)
{
    GpuLensReport &out = report ? *report : lastReport;
    out = {};
    const bool wantLines = report != nullptr;
    const auto line = [&](const QString &text) {
        if (wantLines)
            out.lines.append(text);
    };
    if (!prepare(time, error)) {
        runner.release();
        return {};
    }
    out.assigned = assigned;
    out.scriptMs = scriptMs;
    out.resolveMs = resolveMs;
    QElapsedTimer clock;
    clock.start();
    QList<FacePoints> faces;
    if (trackFaces) {
        if (options.overrideFaces) {
            faces = options.faces;
        } else {
            faces = tracker.locate(frame, options.trackingWidth);
        }
    }
    out.faces = faces;
    // SNAPCAM_DUMP_LANDMARKS=FILE: a line a frame, "frame N | the first face's points | the tracker's
    // 468 raw points | what the tracker said besides", for fitting the point and head tables.
    static FILE *const dump = qEnvironmentVariableIsSet("SNAPCAM_DUMP_LANDMARKS") ? fopen(qgetenv("SNAPCAM_DUMP_LANDMARKS").constData(), "w") : nullptr;
    if (dump) {
        static int dumped = 0;
        fprintf(dump, "frame %d |", dumped++);
        if (!faces.isEmpty())
            for (const QPointF &point : faces[0])
                fprintf(dump, " %.3f %.3f", point.x(), point.y());
        fprintf(dump, " |");
        const auto meshes = tracker.meshPoints();
        if (!meshes.isEmpty())
            for (const QPointF &point : meshes[0])
                fprintf(dump, " %.3f %.3f", point.x(), point.y());
        fprintf(dump, " |");
        const auto extras = tracker.meshExtras();
        if (!extras.isEmpty())
            for (float value : extras[0])
                fprintf(dump, " %.5f", double(value));
        fprintf(dump, "\n");
        fflush(dump);
    }
    // Our own basis laid over each face (ownfacefit.h), from the tracker's 468 points and the
    // expression scores it read. A face keeps its place in the list while it is followed.
    ownFits.clear();
    basisPoses->clear();
    basisCandide.clear();
    if (!ownBasis.isEmpty() && trackFaces && !faces.isEmpty()) {
        const QList<QList<QPointF>> dense = tracker.meshPoints();
        const QList<QList<float>> read = tracker.meshExtras();
        if (dense.size() == faces.size()) {
            ownStates.resize(faces.size());
            const double focal = 0.5 * frame.width() / std::tan(qDegreesToRadians(41.0));
            const std::array<double, 7> &placing = basisFrame();
            static const bool compare = qEnvironmentVariableIntValue("SNAPCAM_HEAD_COMPARE");
            for (qsizetype i = 0; i < faces.size(); ++i) {
                const std::vector<float> scores = i < read.size() ? ownExpressionWeights(ownBasis.expressionNames, read[i]) : std::vector<float>();
                // A single picture is fitted afresh; a camera's face is carried from frame to frame.
                const OwnFaceFit fit = fitOwnFace(ownBasis, dense[i], frame.size(), focal, scores, options.modelsMayLag ? &ownStates[i] : nullptr);
                ownFits.append(fit);
                if (!fit.valid)
                    continue;
                float values[9];
                for (int k = 0; k < 9; ++k)
                    values[k] = float(fit.rotation[size_t(k)]);
                const QQuaternion turn = QQuaternion::fromRotationMatrix(QMatrix3x3(values));
                const QQuaternion frameTurn = QQuaternion::fromEulerAngles(float(placing[4]), float(placing[5]), float(placing[6]));
                HeadPose pose{{frame.width() * .5, frame.height() * .5}, focal, turn * frameTurn, {}};
                pose.translation = QVector3D(float(fit.translation[0]), float(fit.translation[1]), float(fit.translation[2])) * float(placing[0]) +
                                   turn.rotatedVector(QVector3D(float(placing[1]), float(placing[2]), float(placing[3])));
                basisPoses->append({faces[i][0], pose});
                // The Candide model for this face: each vertex goes with its place on the fitted
                // basis, then from the basis's space to the head's and the model's own units.
                if (!candideOnBasis.isEmpty()) {
                    QList<QVector3D> vertices;
                    vertices.reserve(candideOnBasis.size());
                    const QQuaternion back = frameTurn.conjugated();
                    const QVector3D middle{float(placing[1]), float(placing[2]), float(placing[3])};
                    for (const BasisPlace &place : std::as_const(candideOnBasis)) {
                        QVector3D at = place.rest;
                        for (int k = 0; k < 3; ++k)
                            at += fit.model[size_t(place.points[size_t(k)])] * place.weights[size_t(k)];
                        const QVector3D inHead = back.rotatedVector(at * float(placing[0]) - middle);
                        vertices.append((inHead - candideToHeadOffset) / candideToHeadScale);
                    }
                    while (basisCandide.size() <= i)
                        basisCandide.append(QList<QVector3D>());
                    basisCandide[i] = vertices;
                    if (compare) {
                        QVector3D mean;
                        float worst = 0, total = 0;
                        int which = 0;
                        for (qsizetype v = 0; v < vertices.size(); ++v) {
                            const QVector3D moved = (vertices[v] - candide.vertices[v]) * candideToHeadScale;
                            mean += moved / float(vertices.size());
                            total += moved.lengthSquared();
                            if (moved.length() > worst)
                                worst = moved.length(), which = int(v);
                        }
                        if (headRegressor.valid) {
                            const RegressedHead head = regressHead(headRegressor, QList<QPointF>(faces[i].begin(), faces[i].begin() + 68), frame.size(), 1.0);
                            if (head.valid) {
                                const QList<QVector3D> theirs = head.vertices(headRegressor);
                                float apart = 0, theirMove = 0, along = 0;
                                QVector3D offset;
                                for (qsizetype v = 0; v < vertices.size() && v < theirs.size(); ++v) {
                                    const QVector3D a = (vertices[v] - candide.vertices[v]) * candideToHeadScale, b = (theirs[v] - candide.vertices[v]) * candideToHeadScale;
                                    apart += (a - b).lengthSquared();
                                    theirMove += b.lengthSquared();
                                    along += QVector3D::dotProduct(a, b);
                                    offset += (a - b) / float(vertices.size());
                                }
                                fprintf(stderr, "headcmp candide vs original: theirs moved rms %.2f cm, ours minus theirs rms %.2f (mean %.2f %.2f %.2f), ours along theirs %.2f\n",
                                        std::sqrt(theirMove / float(vertices.size())), std::sqrt(apart / float(vertices.size())), offset.x(), offset.y(), offset.z(),
                                        theirMove > 0 ? along / theirMove : 0.f);
                                if (qEnvironmentVariableIsSet("SNAPCAM_HEAD_COMPARE_POINTS"))
                                    for (qsizetype v = 0; v < vertices.size() && v < theirs.size(); ++v)
                                        fprintf(stderr, "headcmp vertex %d rest %.3f %.3f %.3f ours %.3f %.3f %.3f theirs %.3f %.3f %.3f\n", int(v),
                                                candide.vertices[v].x(), candide.vertices[v].y(), candide.vertices[v].z(), vertices[v].x(), vertices[v].y(),
                                                vertices[v].z(), theirs[v].x(), theirs[v].y(), theirs[v].z());
                            }
                        }
                        fprintf(stderr, "headcmp candide: moved rms %.2f cm, mean %.2f %.2f %.2f, worst %.2f at vertex %d\n",
                                std::sqrt(total / float(vertices.size())), mean.x(), mean.y(), mean.z(), worst, which);
                    }
                }
                if (compare) {
                    // SNAPCAM_HEAD_COMPARE=1: the basis's raw fit beside the original's head, for fitting the frame.
                    fprintf(stderr, "headcmp basis %.4f %.4f %.4f", fit.translation[0], fit.translation[1], fit.translation[2]);
                    for (double value : fit.rotation)
                        fprintf(stderr, " %.5f", value);
                    fprintf(stderr, " residual %.3f", fit.residual);
                    if (headRegressor.valid) {
                        const RegressedHead head = regressHead(headRegressor, QList<QPointF>(faces[i].begin(), faces[i].begin() + 68), frame.size(), 1.0);
                        if (head.valid) {
                            float r[9];
                            for (int row = 0; row < 3; ++row)
                                for (int column = 0; column < 3; ++column)
                                    r[row * 3 + column] = float(head.rotation[row][column]);
                            const QQuaternion q = QQuaternion::fromRotationMatrix(QMatrix3x3(r));
                            const QVector3D middle = head.translation * 10.4f - q.rotatedVector(QVector3D(0, 7.5f, 9.0f));
                            fprintf(stderr, " original %.4f %.4f %.4f", middle.x(), middle.y(), middle.z());
                            for (float value : r)
                                fprintf(stderr, " %.5f", value);
                        }
                    }
                    if (const auto four = fourPointHeadPose(faces[i], frame.size())) {
                        const QMatrix3x3 r = four->rotation.toRotationMatrix();
                        fprintf(stderr, " four %.4f %.4f %.4f", four->translation.x(), four->translation.y(), four->translation.z());
                        for (int k = 0; k < 9; ++k)
                            fprintf(stderr, " %.5f", r.constData()[(k % 3) * 3 + k / 3]);
                    }
                    fprintf(stderr, "\nheadpts");
                    for (const QPointF &point : dense[i].mid(0, ownBasis.points))
                        fprintf(stderr, " %.3f %.3f", point.x(), point.y());
                    fprintf(stderr, " |");
                    for (float value : i < read.size() ? read[i] : QList<float>())
                        fprintf(stderr, " %.4f", value);
                    fprintf(stderr, "\n");
                }
            }
        } else {
            ownStates.clear();
        }
    } else {
        ownStates.clear();
    }
    // Where the faces' points are on the screen, for scripts that ask a head (they get it at the next frame).
    if (host && trackFaces && frame.width() > 0 && frame.height() > 0) {
        QList<QList<QPointF>> found;
        for (const FacePoints &face : std::as_const(faces)) {
            QList<QPointF> points;
            for (const QPointF &point : face)
                points.append({point.x() / frame.width(), point.y() / frame.height()});
            found.append(points);
        }
        trackedFaces = found;
    }
    // What the faces are doing, for scripts that wait for a mouth to open and the like.
    if (host && trackFaces) {
        while (faceDetectors.size() < faces.size())
            faceDetectors.append(FaceEventDetector());
        QList<QHash<QString, double>> expressionWeights;
        // Our own tracker's reading of the expression (ownexpressions.h): used when the original's
        // face mesh files are not there, or always with SNAPCAM_OWN_EXPRESSIONS=1, for comparing.
        static const bool preferOwn = qEnvironmentVariableIntValue("SNAPCAM_OWN_EXPRESSIONS");
        const QList<QList<float>> read = tracker.meshExtras();
        for (qsizetype i = 0; i < faceDetectors.size(); ++i) {
            FaceMeasures measures;
            if (i < faces.size()) {
                const QList<QPointF> points(faces[i].begin(), faces[i].begin() + 68);
                measureLandmarks(points, measures);
                const QHash<QString, double> own = read.size() == faces.size() && (preferOwn || faceMeshModel.isEmpty())
                                                       ? namedOwnExpressions(read[i])
                                                       : QHash<QString, double>();
                if (!own.isEmpty()) {
                    const auto both = [&](const char *left, const char *right) { return (own.value(left) + own.value(right)) / 2; };
                    measures.jawOpen = own.value("JawOpen");
                    measures.browsUp = both("BrowsUpLeft", "BrowsUpRight");
                    measures.browsDown = both("BrowsDownLeft", "BrowsDownRight");
                    measures.smile = both("MouthSmileLeft", "MouthSmileRight");
                    measures.pucker = own.value("LipsPucker");
                    measures.blink = both("EyeBlinkLeft", "EyeBlinkRight");
                    expressionWeights.append(own);
                } else if (!faceMeshModel.isEmpty()) {
                    const FaceMeshFit fit = faceMeshFitFor(int(i), faces[i], frame.size(), 368.118 / 360 * frame.height());
                    const auto weight = [&](const char *name) {
                        const int index = faceMeshModel.expression(name);
                        return fit.valid && index >= 0 ? double(fit.weights[size_t(index)]) : -1.0;
                    };
                    const auto both = [&](const char *left, const char *right) {
                        const double a = weight(left), b = weight(right);
                        return a < 0 || b < 0 ? -1.0 : (a + b) / 2;
                    };
                    measures.jawOpen = weight("JawOpen");
                    measures.browsUp = both("BrowsUpLeft", "BrowsUpRight");
                    measures.browsDown = both("BrowsDownLeft", "BrowsDownRight");
                    measures.smile = both("MouthSmileLeft", "MouthSmileRight");
                    measures.pucker = weight("LipsPucker");
                    measures.blink = both("EyeBlinkLeft", "EyeBlinkRight");
                    QHash<QString, double> named;
                    if (fit.valid) {
                        const int count = std::min(faceMeshModel.expressions, int(fit.weights.size()));
                        for (int e = 0; e < count; ++e)
                            named.insert(QString::fromLatin1(faceMeshModel.expressionNames.at(e)), double(fit.weights[size_t(e)]));
                    }
                    expressionWeights.append(named);
                } else {
                    expressionWeights.append(QHash<QString, double>());
                }
            } else {
                expressionWeights.append(QHash<QString, double>());
            }
            const QList<QString> events = faceDetectors[i].update(measures);
            for (const QString &event : events) {
                faceEventQueue.append({event, int(i)});
                line(QStringLiteral("face event: %1 (face %2)").arg(event).arg(i));
            }
        }
        if (qEnvironmentVariableIntValue("SNAPCAM_SHOW_EXPRESSIONS"))
            for (const auto &weights : std::as_const(expressionWeights)) {
                QStringList shown;
                for (auto it = weights.cbegin(); it != weights.cend(); ++it)
                    if (it.value() > 0.08)
                        shown.append(QStringLiteral("%1=%2").arg(it.key()).arg(it.value(), 0, 'f', 2));
                shown.sort();
                fprintf(stderr, "expressions: %s\n", qPrintable(shown.join(' ')));
            }
        if (host && !expressionWeights.isEmpty()) {
            const auto give = [scripts = host, weights = expressionWeights](QString &problem) {
                return scripts->setFaceExpressions(weights, problem);
            };
            if (guarded(give, error))
                scriptState = host->result();
            else if (host)
                return QImage();
            else
                error.clear();
        }
        drainAudio();
    }
    if (bodyNeeded && bodyTracker.started())
        bodyTracker.locate(frame, body);
    if (qEnvironmentVariableIsSet("SNAPCAM_SHOW_BODY")) {
        const BodyPose::Joint &hips = body.joints[23];
        fprintf(stderr, "body pose: %s hips %.3f %.3f %.3f vis %.2f\n", body.valid ? "valid" : "none",
                hips.x, hips.y, hips.z, hips.visibility);
    }
    if (!candide.isEmpty()) {
        QList<CandideFit> fits;
        for (qsizetype i = 0; i < faces.size(); ++i)
            fits.append(fitCandide(candide, QList<QPointF>(faces[i].begin(), faces[i].end()), i < headFits.size() ? &headFits[i] : nullptr));
        headFits = fits;
    } else {
        headFits.clear();
    }
    out.headFits = headFits;
    // The fits that face stretch and points of the face in the picture are drawn from. With the
    // original's head fit they are its: the fitted model seen through the camera, with the scale
    // the head has at its distance. SNAPCAM_FACE_FIT=own keeps the engine's own fit for them.
    QList<CandideFit> faceFits = headFits;
    static const bool ownFaceFit = qEnvironmentVariable("SNAPCAM_FACE_FIT") == "own";
    if (poseFromRegressor && !ownFaceFit) {
        static const double frameScale = qEnvironmentVariable("SNAPCAM_HEAD_FRAME", "1").toDouble();
        for (qsizetype i = 0; i < faceFits.size() && i < faces.size(); ++i) {
            const RegressedHead head = regressHead(headRegressor, QList<QPointF>(faces[i].begin(), faces[i].begin() + 68), frame.size(), frameScale);
            if (!head.valid || head.translation.z() >= 0)
                continue;
            CandideFit &fit = faceFits[i];
            const QPointF middle(frame.width() * .5, frame.height() * .5);
            const auto seen = [&](const QVector3D &point) {
                QVector3D at = head.translation;
                for (int row = 0; row < 3; ++row)
                    at[row] += float(head.rotation[row][0] * point.x() + head.rotation[row][1] * point.y() + head.rotation[row][2] * point.z());
                return QPointF(middle.x() + head.focal * at.x() / -at.z(), middle.y() - head.focal * at.y() / -at.z());
            };
            for (int row = 0; row < 3; ++row)
                for (int column = 0; column < 3; ++column)
                    fit.rotation[row][column] = head.rotation[row][column];
            fit.scale = head.focal / -head.translation.z();
            fit.translation = seen(QVector3D());
            fit.vertices.clear();
            for (const QVector3D &vertex : head.vertices(headRegressor))
                fit.vertices.append(seen(vertex));
            fit.valid = true;
        }
    }
    // With our own basis giving the poses, the same from it: the model's vertices for the fitted
    // face (basisCandide) seen through the camera under the head's pose.
    if (poseFromBasis && !ownFaceFit) {
        for (qsizetype i = 0; i < faceFits.size() && i < faces.size() && i < basisCandide.size(); ++i) {
            const auto pose = estimateHeadPose(faces[i], frame.size());
            if (!pose || basisCandide[i].isEmpty())
                continue;
            const auto seen = [&](const QVector3D &point) {
                const QVector3D at = pose->rotation.rotatedVector(point * candideToHeadScale + candideToHeadOffset) + pose->translation;
                return std::pair<QPointF, float>(QPointF(pose->center.x() + pose->focal * at.x() / -at.z(), pose->center.y() - pose->focal * at.y() / -at.z()), at.z());
            };
            const auto origin = seen(QVector3D());
            if (origin.second >= 0)
                continue;
            CandideFit &fit = faceFits[i];
            const QMatrix3x3 turn = pose->rotation.toRotationMatrix();
            for (int row = 0; row < 3; ++row)
                for (int column = 0; column < 3; ++column)
                    fit.rotation[row][column] = turn(row, column);
            fit.scale = pose->focal / (-origin.second / candideToHeadScale);
            fit.translation = origin.first;
            fit.vertices.clear();
            for (const QVector3D &vertex : std::as_const(basisCandide[i]))
                fit.vertices.append(seen(vertex).first);
            fit.valid = true;
        }
    }
    // A point on the face a Head is attached to, in head space: three Candide vertices
    // weighted, on the model as the fitted expression moves it (so that something
    // pinned to a lip follows the mouth). SNAPCAM_RIGID_ATTACH=1 keeps the resting model.
    QHash<int, QList<QVector3D>> expressive;
    const auto attachPoint = [&](int face, const std::array<int, 3> &vertices, const std::array<float, 3> &weights) {
        static const bool rigid = qEnvironmentVariableIntValue("SNAPCAM_RIGID_ATTACH");
        const QList<QVector3D> *model = &candide.vertices;
        // With the original's head fit the model is the one it fitted: the person's proportions
        // and the expression, all 24 unit weights as the network gave them. SNAPCAM_HEAD_SHAPE=0
        // keeps the model below (the resting one with the jaw moved).
        static const bool fittedShape = qEnvironmentVariable("SNAPCAM_HEAD_SHAPE", "1").toInt();
        if (!rigid && fittedShape && headRegressor.valid && poseFromRegressor && face >= 0 && face < faces.size()) {
            if (!expressive.contains(face)) {
                static const double frameScale = qEnvironmentVariable("SNAPCAM_HEAD_FRAME", "1").toDouble();
                const RegressedHead head = regressHead(headRegressor, QList<QPointF>(faces[face].begin(), faces[face].begin() + 68), frame.size(), frameScale);
                expressive.insert(face, head.valid ? head.vertices(headRegressor) : candide.vertices);
            }
            model = &expressive[face];
        } else if (!rigid && fittedShape && poseFromBasis && face >= 0 && face < basisCandide.size() && !basisCandide[face].isEmpty()) {
            // With our own basis: the model as the fitted face has it.
            model = &basisCandide[face];
        } else if (!rigid && face >= 0 && face < headFits.size() && headFits[face].valid) {
            if (!expressive.contains(face)) {
                // Only the jaw moves the attachment points, and it is set from the landmarks
                // themselves: the gap between the inner lips, in model units, over what the
                // unit moves the lower lip. The fit's own weights are not used: its jaw opens
                // too little (a wide open mouth came out at a fifth of the unit's range), and
                // its other units move the lips of a smiling face further than the original
                // does (two Lenses that measure the lips show nothing on the smiling test
                // portrait in the original).
                QList<double> weights(headFits[face].animation.size(), 0.0);
                const CandideFit &fit = headFits[face];
                for (qsizetype u = 0; u < candide.animation.size() && u < weights.size(); ++u) {
                    if (!candide.animation[u].name.contains("JawDrop") || fit.scale <= 0 || candide.vertices.size() <= 87)
                        continue;
                    double moved = 0;
                    for (const auto &move : candide.animation[u].moves)
                        if (move.vertex == 40)
                            moved = -move.offset.y();
                    if (moved <= 0)
                        continue;
                    const QPointF upper = faces[face][62], lower = faces[face][66];
                    const double gap = std::hypot(upper.x() - lower.x(), upper.y() - lower.y()) / fit.scale;
                    const double rest = candide.vertices[87].y() - candide.vertices[40].y();
                    // The first 0.065 units (6 mm) of gap do not count: lips parted in a smile are
                    // not an open jaw. Set on captures of two mouth-opening Lenses (57046980893,
                    // 59100940885), which show nothing on the smiling test portrait in the original.
                    // SNAPCAM_JAW="deadzone,gain" overrides the two, for fitting them against captures.
                    static const QStringList jawTrial = qEnvironmentVariable("SNAPCAM_JAW").split(',', Qt::SkipEmptyParts);
                    const double deadZone = jawTrial.size() == 2 ? jawTrial[0].toDouble() : jawDeadZone;
                    const double gain = jawTrial.size() == 2 ? jawTrial[1].toDouble() : jawGain;
                    weights[u] = std::clamp((gap - rest - deadZone) * gain / moved, candide.animation[u].low, candide.animation[u].high);
                }
                expressive.insert(face, candide.shaped({}, weights));
            }
            model = &expressive[face];
        }
        QVector3D point;
        for (int i = 0; i < 3; ++i)
            if (vertices[size_t(i)] >= 0 && vertices[size_t(i)] < model->size())
                point += model->at(vertices[size_t(i)]) * weights[size_t(i)];
        return point * candideToHeadScale + candideToHeadOffset;
    };
    // Where each tracked head is in the world, for scripts that ask (they get it at the next frame).
    if (host && trackFaces) {
        for (const LensHeadBinding &binding : std::as_const(draws.heads)) {
            if (binding.faceIndex < 0 || binding.faceIndex >= faces.size() || (binding.attachment == 2 && candide.isEmpty()) ||
                (binding.attachment != 0 && binding.attachment != 1 && binding.attachment != 2))
                continue; // 1, the Candide centre, is answered as the head's centre
            const auto pose = estimateHeadPose(faces[binding.faceIndex], frame.size());
            if (!pose)
                continue;
            QMatrix4x4 head;
            head.translate(pose->translation);
            head.rotate(pose->rotation);
            // The face model's points for scripts that pin things to them: in the camera's space, as
            // the client answers (it applies no camera or object matrix).
            if (!candide.isEmpty()) {
                QList<QVector3D> points;
                points.reserve(candide.vertices.size());
                for (int vertex = 0; vertex < candide.vertices.size(); ++vertex)
                    points.append(head.map(attachPoint(binding.faceIndex, {vertex, -1, -1}, {1, 0, 0})));
                trackedPoints.insert(binding.object, points);
            }
            if (binding.attachment == 2)
                head.translate(attachPoint(binding.faceIndex, binding.attachVertex, binding.attachWeight));
            const QMatrix4x4 world = binding.cameraWorld * head;
            float rotation[9];
            for (int row = 0; row < 3; ++row)
                for (int column = 0; column < 3; ++column)
                    rotation[row * 3 + column] = world(row, column);
            trackedHeads.insert(binding.object, {world.map(QVector3D(0, 0, 0)), QQuaternion::fromRotationMatrix(QMatrix3x3(rotation))});
        }
    }
    out.trackMs = clock.nsecsElapsed() / 1e6;
    clock.restart();
    if (options.liveBodyMask) {
        const QImage mask = options.liveBodyMask();
        if (!mask.isNull())
            options.masks.insert("body", mask);
        out.maskMs = clock.nsecsElapsed() / 1e6;
        clock.restart();
    }
    if (options.liveHairMask) {
        const QImage mask = options.liveHairMask();
        if (!mask.isNull())
            options.masks.insert("hair", mask);
    }
    // A camera masked to the face: no model here marks faces, so the mask is drawn from the tracked
    // points, white inside the jaw line and a forehead line a little above the brows.
    if (!options.masks.contains("face") && maskKinds().contains("face")) {
        QList<QList<QPointF>> outlines;
        for (const auto &face : std::as_const(faces))
            if (face.size() >= 68)
                outlines.append(QList<QPointF>(face.begin(), face.begin() + 68));
        options.masks.insert("face", faceMaskFromPoints(outlines, frame.size()));
    }
    // A Lens that repaints the head bald: its own model does it (baldhead.h). Where the model
    // cannot be run, the hair is painted over instead (hairhide.h), which needs a hair mask.
    QImage bald;
    QList<QList<QPointF>> heads;
    for (const auto &face : std::as_const(faces))
        if (face.size() >= 68)
            heads.append(QList<QPointF>(face.begin(), face.begin() + 68));
    // SNAPCAM_BALD_MODEL=0 keeps the painting-over; SNAPCAM_BALD_SQUARE="sides,lift" places the square, for fitting it.
    // A bald-head model its script builds is run and shown as any model a script builds (below), not here.
    const bool builtByScript = std::any_of(draws.models.cbegin(), draws.models.cend(), [&](const LensDrawList::Model &model) {
        return model.file.toUtf8() == draws.hairModelFile;
    }) && qEnvironmentVariable("SNAPCAM_SCRIPT_MODELS", "1") != "0";
    static const bool ownModelAsked = qEnvironmentVariable("SNAPCAM_BALD_MODEL", "1") != "0";
    const bool ownModel = ownModelAsked && !builtByScript;
    if (draws.hidesHair && ownModel && !draws.hairModelFile.isEmpty() && !baldModelRead) {
        baldModelRead = true;
        const QByteArray file = archiveMember(archive, draws.hairModelFile, 64 * 1024 * 1024);
        if (file.isEmpty())
            baldModelProblem = QStringLiteral("the archive has no %1").arg(QString::fromUtf8(draws.hairModelFile));
        else
            dnn::readModel(file, *baldModel, baldModelProblem);
    }
    if (draws.hidesHair && ownModel && !baldModel->isEmpty() && !heads.isEmpty()) {
        baldhead::Settings settings;
        settings.textureScale = draws.faceCropScale;
        settings.mouthWeight = draws.faceCropMouthWeight;
        settings.edgecrop = draws.baldEdgeCrop;
        settings.edgeBlur = draws.baldEdgeBlur;
        settings.fades = !draws.hairModelByComponent;
        settings.condition = draws.hairModelCondition;
        const QStringList placed = qEnvironmentVariable("SNAPCAM_BALD_SQUARE").split(',', Qt::SkipEmptyParts);
        if (placed.size() == 2)
            settings.faceSides = placed[0].toDouble(), settings.lift = placed[1].toDouble();
        QList<baldhead::Square> squares;
        for (const auto &head : std::as_const(heads))
            squares.append(baldhead::squareFor(head, settings));
        // SNAPCAM_MODELS_MAY_LAG=1 takes the live camera's way for a single picture too, for checking it.
        static const bool lagAsked = qEnvironmentVariableIntValue("SNAPCAM_MODELS_MAY_LAG");
        if (options.modelsMayLag || lagAsked) {
            // The newest answers there are go on the faces where they are now; the next ones are
            // worked out from this picture meanwhile. Only the first picture waits.
            const auto finished = [&] {
                QList<dnn::Tensor> answers = baldJob.get();
                if (!answers.isEmpty())
                    baldAnswers = answers;
            };
            if (baldJob.valid() && baldJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                finished();
            if (!baldJob.valid())
                baldJob = std::async(std::launch::async, [camera = frame.convertToFormat(QImage::Format_RGB888), model = baldModel, squares, settings] {
                    QList<dnn::Tensor> answers;
                    QString problem;
                    for (const baldhead::Square &square : squares) {
                        dnn::Tensor made;
                        // Faces are answered apart, each from the camera picture as it came.
                        if (square.side > 2 && !baldhead::answered(camera, *model, square, settings, made, problem))
                            return QList<dnn::Tensor>();
                        answers.append(made);
                    }
                    return answers;
                });
            if (baldAnswers.isEmpty())
                finished();
            if (!baldAnswers.isEmpty()) {
                bald = frame.convertToFormat(QImage::Format_RGB888);
                for (qsizetype i = 0; i < squares.size() && i < baldAnswers.size(); ++i)
                    baldhead::laidOver(bald, baldAnswers[i], squares[i], settings);
            } else {
                baldModelProblem = QStringLiteral("it gave no answer");
            }
        } else {
            if (baldMade.isNull() || baldFrom != frame || baldFaces != heads) {
                QString problem;
                baldMade = baldhead::repainted(frame, *baldModel, squares, settings, problem);
                baldFrom = frame;
                baldFaces = heads;
                if (baldMade.isNull())
                    baldModelProblem = problem;
            }
            bald = baldMade;
        }
    }
    if (!bald.isNull()) {
        line(QStringLiteral("hair hidden: the Lens's bald-head model repainted the head (%1 faces)").arg(heads.size()));
    } else if (draws.hidesHair && !builtByScript && options.masks.contains("hair")) {
        bald = hideHair(frame, options.masks.value("hair"), heads);
        line(QStringLiteral("hair hidden: the Lens's own bald-head model is not run%1; the hair is painted over (%2 faces)")
                 .arg(baldModelProblem.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(baldModelProblem))
                 .arg(heads.size()));
    } else if (draws.hairModelOff) {
        line(QStringLiteral("hair not hidden: the Lens has its bald-head model turned off"));
    } else if (draws.hidesHair && builtByScript) {
        line(QStringLiteral("hair hidden by the Lens's own image: its script builds the bald-head model"));
    } else if (draws.hidesHair) {
        line(QStringLiteral("hair not hidden: the Lens repaints the head bald, and no hair mask was given"));
    }
    // Masks for materials that sample one: as given, or the complement of the other of body and
    // background. Nothing here finds the sky, so that mask is empty (as for a camera masked to it).
    runner.segmentationMasks.clear();
    for (const QString &kind : std::as_const(draws.segmentationKinds)) {
        const QString other = kind == "body" ? "background" : kind == "background" ? "body" : "";
        QImage mask = options.masks.value(kind);
        if (mask.isNull() && options.masks.contains(other)) {
            mask = options.masks.value(other).convertToFormat(QImage::Format_Grayscale8);
            mask.invertPixels();
        }
        if (mask.isNull() && kind == "sky") {
            mask = QImage(frame.size(), QImage::Format_Grayscale8);
            mask.fill(Qt::black);
        }
        if (!mask.isNull())
            runner.segmentationMasks.insert(kind, mask.convertToFormat(QImage::Format_Grayscale8));
    }
    // Face textures: the camera picture cut to each named face. Without that face none is made,
    // and what would show it is left out.
    for (const LensDrawList::FaceTexture &wanted : std::as_const(draws.faceTextures)) {
        if (wanted.faceIndex < 0 || wanted.faceIndex >= heads.size())
            continue;
        facetexture::Settings settings;
        settings.faceIndex = wanted.faceIndex, settings.region = wanted.region;
        settings.scaleX = wanted.scaleX, settings.scaleY = wanted.scaleY, settings.offsetX = wanted.offsetX, settings.offsetY = wanted.offsetY;
        // SNAPCAM_FACE_TEXTURE="side,above,below" sets the margins, for fitting them.
        const QStringList margins = qEnvironmentVariable("SNAPCAM_FACE_TEXTURE").split(',', Qt::SkipEmptyParts);
        if (margins.size() == 3)
            settings.side = margins[0].toDouble(), settings.above = margins[1].toDouble(), settings.below = margins[2].toDouble();
        const QImage cut = facetexture::cut(frame, heads[wanted.faceIndex], settings);
        if (!cut.isNull())
            runner.segmentationMasks.insert(wanted.key, cut);
    }
    // Models scripts built: each is run on its face's square of the camera picture with the numbers
    // its script gave, its pictures handed to the materials that show them and its numbers kept
    // for the script's next frame.
    QHash<int, baldhead::Square> cropSquares;
    const auto cropSquare = [&](int face, double scale, double mouthWeight) {
        baldhead::Settings settings;
        settings.textureScale = scale;
        settings.mouthWeight = mouthWeight;
        return face >= 0 && face < heads.size() ? baldhead::squareFor(heads[face], settings) : baldhead::Square();
    };
    if (!draws.models.isEmpty() && qEnvironmentVariable("SNAPCAM_SCRIPT_MODELS", "1") != "0") {
        // What one run needs, gathered here so that it can be made on another thread.
        QList<ScriptModelJob> jobs;
        const auto given = host ? host->modelInputs() : QHash<QString, QHash<QString, QList<float>>>();
        for (const LensDrawList::Model &wanted : std::as_const(draws.models)) {
            auto &model = scriptModels[wanted.file];
            if (!model) {
                model = std::make_shared<dnn::Model>();
                QString problem;
                const QByteArray file = archiveMember(archive, wanted.file.toUtf8(), 64 * 1024 * 1024);
                if (file.isEmpty() || !dnn::readModel(file, *model, problem)) {
                    *model = {};
                    scriptModelProblems[wanted.file] = file.isEmpty() ? QStringLiteral("not in the archive") : problem;
                }
            }
            if (model->isEmpty()) {
                line(QStringLiteral("model not run: %1: %2").arg(wanted.file, scriptModelProblems.value(wanted.file)));
                continue;
            }
            ScriptModelJob job;
            job.wanted = wanted;
            job.model = model;
            job.numbers = given.value(wanted.component);
            for (const auto &input : wanted.inputs)
                if (input.crop)
                    job.square = cropSquare(input.face, input.scale, input.mouthWeight);
            jobs.append(job);
        }
        const auto answer = [](const QImage &camera, const QList<ScriptModelJob> &jobs) {
            ScriptModelAnswers answers;
            answers.made = true;
            QElapsedTimer modelClock;
            modelClock.start();
            for (const ScriptModelJob &job : jobs) {
                const LensDrawList::Model &wanted = job.wanted;
                const dnn::Model &model = *job.model;
                dnn::Tensor picture, made;
                QHash<QByteArray, dnn::Tensor> extras, others;
                bool fed = true;
                for (const auto &input : wanted.inputs) {
                    const QByteArray name = input.name.toLatin1();
                    if (input.crop) {
                        if (name != model.input || !(job.square.side > 2) || model.channels != 3) {
                            fed = false;
                            break;
                        }
                        picture = scriptmodel::cut(camera, job.square, model.channels, model.height, model.width);
                        continue;
                    }
                    for (const dnn::Model::Extra &extra : model.extras) {
                        if (extra.name != name)
                            continue;
                        dnn::Tensor numbers;
                        numbers.shape(extra.channels, extra.height, extra.width);
                        const QList<float> values = job.numbers.value(input.name);
                        for (qsizetype i = 0; i < values.size() && size_t(i) < numbers.values.size(); ++i)
                            numbers.values[size_t(i)] = values[i];
                        extras.insert(name, numbers);
                    }
                }
                QString problem;
                if (!fed || picture.values.empty() || !dnn::run(model, picture, made, problem, extras, &others)) {
                    answers.lines.append(QStringLiteral("model not run: %1: %2")
                                             .arg(wanted.file, !problem.isEmpty() ? problem
                                                               : !fed ? QStringLiteral("its face is not there")
                                                                      : QStringLiteral("it is given no picture")));
                    continue;
                }
                others.insert(model.output, made);
                for (const auto &output : wanted.outputs) {
                    const auto found = others.constFind(output.name.toLatin1());
                    if (found == others.constEnd())
                        continue;
                    // Upside down, as the client hands it over: its texture's own transform (below) turns it back.
                    if (!output.key.isEmpty())
                        answers.pictures.insert(output.key, scriptmodel::picture(*found).mirrored(false, true));
                    else if (found->values.size() <= 4096)
                        answers.numbers[wanted.component][output.name] = QList<float>(found->values.begin(), found->values.end());
                }
                answers.lines.append(QStringLiteral("model run: %1 (%2 ms)").arg(wanted.file).arg(modelClock.restart()));
            }
            return answers;
        };
        // On a live camera the answer may lag, as the hair template's does: every frame shows the newest
        // pictures there are, over the face where it is now, while the next ones are worked out from this
        // frame on another thread; only the first frame waits. A single picture waits for its own.
        static const bool modelLagAsked = qEnvironmentVariableIntValue("SNAPCAM_MODELS_MAY_LAG");
        if (options.modelsMayLag || modelLagAsked) {
            const auto finished = [&] {
                ScriptModelAnswers next = scriptModelJob.get();
                if (next.made)
                    scriptModelAnswers = next;
            };
            if (scriptModelJob.valid() && scriptModelJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                finished();
            if (!scriptModelJob.valid() && !jobs.isEmpty())
                scriptModelJob = std::async(std::launch::async, [answer, camera = frame.convertToFormat(QImage::Format_RGB888), jobs] { return answer(camera, jobs); });
            if (!scriptModelAnswers.made && scriptModelJob.valid())
                finished();
        } else {
            scriptModelAnswers = answer(frame.convertToFormat(QImage::Format_RGB888), jobs);
        }
        for (auto it = scriptModelAnswers.pictures.constBegin(); it != scriptModelAnswers.pictures.constEnd(); ++it)
            runner.segmentationMasks.insert(it.key(), it.value());
        for (auto it = scriptModelAnswers.numbers.constBegin(); it != scriptModelAnswers.numbers.constEnd(); ++it)
            modelNumbers[it.key()] = it.value();
        for (const QString &text : std::as_const(scriptModelAnswers.lines))
            line(text);
    }
    const LensRenderPlan &plan = draws.plan;
    // SNAPCAM_FULL_TARGETS=1 draws every render target at the frame's size, as before, for comparing.
    static const bool fullTargets = qEnvironmentVariableIntValue("SNAPCAM_FULL_TARGETS");
    if (!runner.beginFrame(bald.isNull() ? frame : bald, plan.targets, error, fullTargets ? QHash<QString, QSize>() : plan.targetSizes)) {
        runner.release();
        return {};
    }
    // Cameras draw in plan order, each into its own render target. Post effects,
    // screen quads and (with a face model) face effects are drawn; other visual
    // types are counted as pending.
    static const char *const startNames[] = {"keep", "camera", "color", "target", "unsupported"};
    // Where every scene object is at this time, animations played.
    // SNAPCAM_REST_POSE=1 leaves animations unplayed, for telling a pose fault from an animation fault.
    static const bool restPose = qEnvironmentVariableIsSet("SNAPCAM_REST_POSE");
    // Where scripts have put objects replaces their stored place (a playing animation still wins where it has keys).
    const auto moved = scriptTransforms(scriptState);
    for (auto it = moved.cbegin(); it != moved.cend(); ++it) {
        const int index = draws.rig.byUid.value(it.key(), -1);
        if (index < 0 || index >= draws.rig.nodes.size())
            continue;
        LensRigNode &node = draws.rig.nodes[index];
        if (it->hasPosition)
            node.position = it->position;
        if (it->hasRotation)
            node.rotation = it->rotation;
        if (it->hasScale)
            node.scale = it->scale;
    }
    // Animation clips a script drives stand where the script has them.
    const auto clipStates = scriptClipStates(scriptState);
    for (LensRigMixer &mixer : draws.rig.mixers) {
        const auto found = clipStates.constFind(mixer.uid);
        if (found == clipStates.constEnd())
            continue;
        for (LensRigClip &clip : mixer.clips) {
            const auto state = found->constFind(clip.layer);
            if (state == found->constEnd())
                continue;
            clip.controlled = true;
            clip.weight = state->weight;
            clip.playing = state->playing;
            clip.position = state->position;
        }
    }
    const QList<QMatrix4x4> placed =
        draws.meshEffects.isEmpty() && draws.insetEffects.isEmpty() ? QList<QMatrix4x4>() : draws.rig.matrices(time, !restPose);
    const auto placedAt = [&](int node, const QMatrix4x4 &stored) {
        return node >= 0 && node < placed.size() ? placed[node] : stored;
    };
    // How far each of a face's 75 points is from the camera. Points that sit on a Candide vertex take that
    // vertex's depth under the head pose; the others take it from the nearest such points in the picture.
    const auto pointDepths = [&](const FacePoints &points, const QQuaternion &rotation, const QVector3D &translation) {
        std::array<float, 75> depth;
        depth.fill(-translation.z());
        QList<std::pair<QPointF, float>> known;
        if (!candide.isEmpty())
            for (const auto &pair : candideLandmarks()) {
                if (pair.vertex >= candide.vertices.size() || pair.landmark >= 75)
                    continue;
                const QVector3D inHead = candide.vertices[pair.vertex] * candideToHeadScale + candideToHeadOffset;
                depth[pair.landmark] = -(rotation.rotatedVector(inHead) + translation).z();
                known.append({points[pair.landmark], depth[pair.landmark]});
            }
        if (!known.isEmpty()) {
            QList<bool> paired(75, false);
            for (const auto &pair : candideLandmarks())
                if (pair.landmark < 75)
                    paired[pair.landmark] = true;
            for (int i = 0; i < 75; ++i) {
                if (paired[i])
                    continue;
                double total = 0, sum = 0;
                for (const auto &entry : std::as_const(known)) {
                    const QPointF apart = entry.first - points[i];
                    const double weight = 1 / (apart.x() * apart.x() + apart.y() * apart.y() + 1);
                    total += weight;
                    sum += weight * entry.second;
                }
                depth[i] = float(sum / total);
            }
        }
        return depth;
    };
    // The same on average: the face's distance, which is nearer than the head's middle.
    const auto faceDistance = [&](const FacePoints &points, const QQuaternion &rotation, const QVector3D &translation) {
        float sum = 0;
        for (float value : pointDepths(points, rotation, translation))
            sum += value / 75;
        return sum;
    };
    // An effect's matrix with the turn of a LookAt on its object or above it. `base` takes the
    // stored space (a head's, or the world) to the world.
    const auto looked = [&](const LensMeshEffect &effect, const QMatrix4x4 &base, const QMatrix4x4 &own) {
        if (!effect.look.on)
            return base * own;
        const QMatrix4x4 turner = placedAt(effect.look.node, effect.look.stored);
        return lookAtTurned(effect.look, base * turner, placedAt(effect.look.targetNode, effect.look.target)) * turner.inverted() * own;
    };
    QMap<QString, int> pending;
    for (const auto &step : plan.cameras) {
        line(QStringLiteral("camera: order %1 \"%2\" target %3%4, %5")
                 .arg(step.renderOrder)
                 .arg(step.object, step.target, step.target == plan.output ? " (output)" : "",
                      step.startsTarget ? startNames[int(step.start.kind)] : "continues"));
        QString reason;
        runner.setSecondOutput({});
        if (!runner.selectTarget(step.target, step.startsTarget ? &step.start : nullptr, reason))
            line("start skipped: " + reason);
        if (!step.second.isEmpty()) {
            runner.setSecondOutput(step.second, step.secondClears ? &step.secondColor : nullptr);
            line(QStringLiteral("camera second output: \"%1\" also writes target %2").arg(step.object, step.second));
        }
        // A camera starts with an empty depth buffer.
        runner.clearDepth();
        // A masked camera needs a segmentation image. A body mask also serves as
        // the complement of a background mask, and the reverse.
        QImage maskImage;
        bool maskInverted = false;
        if (!step.mask.isEmpty()) {
            const QString other = step.maskKind == "body" ? "background" : step.maskKind == "background" ? "body" : "";
            if (options.masks.contains(step.maskKind)) {
                maskImage = options.masks.value(step.maskKind);
            } else if (options.masks.contains(other)) {
                maskImage = options.masks.value(other);
                maskInverted = true;
            }
            // Nothing here finds the sky. A webcam picture rarely has any, so a camera masked to the sky
            // draws nothing: unmasked it would cover the whole picture (Lens 49649510875, whose original
            // shows the wearer untouched).
            if (maskImage.isNull() && step.maskKind == "sky") {
                maskImage = QImage(frame.size(), QImage::Format_Grayscale8);
                maskImage.fill(Qt::black);
            }
            if (maskImage.isNull() || !runner.beginMask(reason)) {
                maskImage = {};
                out.maskSkipped = true;
                line(QStringLiteral("camera mask skipped: \"%1\" needs a %2 mask; drawn unmasked").arg(step.object, step.maskKind));
            } else {
                line(QStringLiteral("camera mask: \"%1\" %2%3")
                         .arg(step.object, step.maskKind, maskInverted ? " (from the complement)" : ""));
            }
        }
        // 3D meshes that share a render order: the ones that do not blend go
        // first, so they are in the depth buffer before anything see-through
        // is drawn. A head occluder hides the arms of glasses this way,
        // whichever comes first in the scene.
        QList<LensVisual> ordered = step.visuals;
        bool liquified = false;
        QHash<int, FaceMeshFit> faceMeshFits; // by face, for this frame
        const auto blends = [&](const LensVisual &visual) {
            for (const auto &effect : draws.meshEffects.value(visual.component))
                for (const auto &pass : effect.passes)
                    if (pass.blendMode != 6 && pass.blendMode != 8) // neither off nor alpha test
                        return true;
            return false;
        };
        for (qsizetype first = 0; first < ordered.size();) {
            qsizetype last = first;
            while (last < ordered.size() && draws.meshEffects.contains(ordered[last].component) &&
                   ordered[last].renderOrder == ordered[first].renderOrder)
                ++last;
            if (last > first + 1) {
                std::stable_partition(ordered.begin() + first, ordered.begin() + last,
                                      [&](const LensVisual &visual) { return !blends(visual); });
                // And before those, what writes no colour at all: an occluder only
                // hides what is drawn after it (the face mesh over eyeballs, seen on
                // Lens 53298900875, where the eyeballs come first in the scene).
                // SNAPCAM_SCENE_ORDER=1 leaves occluders where the scene has them, for comparing.
                static const bool sceneOrder = qEnvironmentVariableIntValue("SNAPCAM_SCENE_ORDER");
                std::stable_partition(ordered.begin() + first, ordered.begin() + last, [&](const LensVisual &visual) {
                    if (sceneOrder)
                        return false;
                    // A visual with several materials goes first when any of them is one.
                    for (const auto &effect : draws.meshEffects.value(visual.component)) {
                        bool colourless = !effect.passes.isEmpty();
                        for (const auto &pass : effect.passes)
                            colourless = colourless && !pass.colorMask[0] && !pass.colorMask[1] && !pass.colorMask[2];
                        if (colourless)
                            return true;
                    }
                    return false;
                });
            }
            first = std::max(last, first + 1);
        }
        for (const auto &visual : std::as_const(ordered)) {
            // For finding which effect is at fault: SNAPCAM_SKIP_VISUAL=<object name> leaves that object's visuals out.
            static const QString left = qEnvironmentVariable("SNAPCAM_SKIP_VISUAL");
            if (!left.isEmpty() && visual.object == left) {
                line(QStringLiteral("left out on request: %1").arg(visual.object));
                continue;
            }
            // Under an object that follows a tracked body: hidden while no body is tracked, which
            // here is always. (The original shows nothing of these on a desktop camera either.)
            if (draws.underBodyTracking.contains(visual.component)) {
                line(QStringLiteral("left out: %1 (%2) is under body or hand tracking, and none is tracked").arg(visual.object, visual.type));
                continue;
            }
            if (trackFaces && draws.faceEffects.contains(visual.component)) {
                for (LensFaceEffect effect : draws.faceEffects.value(visual.component)) {
                    reason = effect.problem;
                    // The face a script chose, where one did.
                    for (auto &write : scriptState.writes) {
                        if (write.kind == "property" && write.name == "faceIndex" && write.target == effect.component && write.value.isDouble()) {
                            effect.faceIndex = write.value.toInt();
                            write.applied = true;
                        }
                    }
                    const GpuMesh mesh =
                        faceMesh(effect, faces, effect.drawMouth ? mouthTriangles : faceTriangles, frame.size());
                    if (reason.isEmpty() && mesh.indices.isEmpty()) {
                        ++out.faceAbsent; // no tracked face with this index in the frame
                        continue;
                    }
                    if (reason.isEmpty() && runner.drawMesh(effect.passes, mesh, time, reason)) {
                        ++out.faceDrawn;
                        line(QStringLiteral("face drawn: order %1 %2 %3").arg(effect.renderOrder).arg(effect.type.mid(10), effect.material));
                        continue;
                    }
                    ++out.faceSkipped;
                    line(QStringLiteral("face skipped: order %1 %2 %3: %4")
                             .arg(effect.renderOrder)
                             .arg(effect.type.mid(10), effect.material, reason));
                }
                continue;
            }
            if (draws.imageEffects.contains(visual.component)) {
                for (const auto &stored : draws.imageEffects.value(visual.component)) {
                    LensImageEffect effect = stored;
                    if (effect.cropFace >= 0) {
                        // Laid over its face's crop square, wherever that is in this frame.
                        const baldhead::Square square = cropSquare(effect.cropFace, effect.cropScale, effect.cropMouthWeight);
                        if (!(square.side > 2)) {
                            line(QStringLiteral("image left out: order %1 %2: its face is not there").arg(effect.renderOrder).arg(effect.material));
                            continue;
                        }
                        const double w = frame.width(), h = frame.height();
                        effect.rect = QRectF((square.centre.x() - square.side / 2) / w * 2 - 1, 1 - (square.centre.y() + square.side / 2) / h * 2,
                                             square.side / w * 2, square.side / h * 2);
                        effect.rotation = -square.turn;
                    }
                    reason = effect.problem;
                    // A model's picture has its first row at v = 0 and a transform of (u, 1 - v) with it, as in the
                    // client: a material that moves its lookups by what the model says (a warp) moves them in the
                    // model's own directions.
                    for (GpuPass &pass : effect.passes)
                        for (const GpuTexture &texture : std::as_const(pass.textures))
                            if (texture.segmentation.startsWith("supplied:model "))
                                for (auto &uniform : pass.uniforms)
                                    if (uniform.name == texture.name + "Transform" && uniform.values.size() == 9)
                                        uniform.values = {1, 0, 0, 0, -1, 0, 0, 1, 1};
                    if (reason.isEmpty() && effect.cropFace >= 0) {
                        // Drawn as the client does: a square from -1 to 1 placed by its matrix, which the
                        // material reads too (it finds the screen under each point of the square with it).
                        const baldhead::Square square = cropSquare(effect.cropFace, effect.cropScale, effect.cropMouthWeight);
                        GpuMesh3D solid;
                        const float corners[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
                        for (const auto &corner : corners)
                            solid.vertices << corner[0] << corner[1] << 0 << 1 << 0 << 0 << 1 << 1 << 0 << 0 << 1 << (corner[0] + 1) / 2 << (corner[1] + 1) / 2
                                           << (corner[0] + 1) / 2 << (corner[1] + 1) / 2;
                        solid.indices = {0, 1, 2, 2, 1, 3};
                        GpuScene3D scene;
                        scene.cameraPosition = QVector3D(0, 0, 1000);
                        scene.model.translate(float(square.centre.x() / frame.width() * 2 - 1), float(1 - square.centre.y() / frame.height() * 2));
                        scene.model.scale(2.0f / frame.width(), 2.0f / frame.height());
                        scene.model.rotate(float(qRadiansToDegrees(-square.turn)), 0, 0, 1);
                        scene.model.scale(float(square.side / 2), float(square.side / 2));
                        if (runner.drawMesh3D(effect.passes, solid, scene, time, reason)) {
                            ++out.imageDrawn;
                            line(QStringLiteral("image drawn: order %1 %2 (over face %3's square)").arg(effect.renderOrder).arg(effect.material).arg(effect.cropFace));
                            continue;
                        }
                    }
                    // A picture with a lit material is lit like anything else in the scene: flat on the screen,
                    // facing the viewer. Drawn as a plain picture it has no lights and comes out black
                    // (Lens 28788907228 shows the camera picture four times through one).
                    const bool lit = std::any_of(effect.passes.cbegin(), effect.passes.cend(), [](const GpuPass &pass) {
                        return std::any_of(pass.defines.cbegin(), pass.defines.cend(), [](const auto &define) { return define.first == "ENABLE_LIGHTING"; });
                    });
                    if (reason.isEmpty() && lit) {
                        const GpuMesh flat = imageMesh(effect, frame.size());
                        GpuMesh3D solid;
                        for (qsizetype v = 0; v * 2 + 1 < flat.positions.size(); ++v) {
                            const float u0 = v * 2 + 1 < flat.texture0.size() ? flat.texture0[v * 2] : 0, v0 = v * 2 + 1 < flat.texture0.size() ? flat.texture0[v * 2 + 1] : 0;
                            const float u1 = v * 2 + 1 < flat.texture1.size() ? flat.texture1[v * 2] : u0, v1 = v * 2 + 1 < flat.texture1.size() ? flat.texture1[v * 2 + 1] : v0;
                            solid.vertices << flat.positions[v * 2] << flat.positions[v * 2 + 1] << 0 << 1 << 0 << 0 << 1 << 1 << 0 << 0 << 1 << u0 << v0 << u1 << v1;
                        }
                        solid.indices = flat.indices;
                        GpuScene3D scene; // no camera: the picture's corners are already where they go on the screen
                        scene.cameraPosition = QVector3D(0, 0, 1000);
                        scene.directional = draws.lights.directional;
                        scene.points = draws.lights.points;
                        scene.ambient = draws.lights.ambient;
                        scene.hasEnvironment = draws.lights.hasEnvironment;
                        scene.envDiffuse = draws.lights.envDiffuse;
                        scene.envSpecular = draws.lights.envSpecular;
                        scene.envExposure = draws.lights.envExposure;
                        scene.envRotation = draws.lights.envRotation;
                        if (!solid.indices.isEmpty() && runner.drawMesh3D(effect.passes, solid, scene, time, reason)) {
                            ++out.imageDrawn;
                            line(QStringLiteral("image drawn: order %1 %2 (lit)").arg(effect.renderOrder).arg(effect.material));
                            continue;
                        }
                    }
                    if (reason.isEmpty() && runner.drawMesh(effect.passes, imageMesh(effect, frame.size()), time, reason)) {
                        ++out.imageDrawn;
                        line(QStringLiteral("image drawn: order %1 %2").arg(effect.renderOrder).arg(effect.material));
                        continue;
                    }
                    // The picture of the Lens's bald-head model: the hair is already painted over
                    // in the camera picture (hairhide.h), so nothing is missing where it would go.
                    if (draws.hairModelOff && reason.contains("ProxyTextureProvider") && effect.material.contains("bald", Qt::CaseInsensitive)) {
                        line(QStringLiteral("image left out: order %1 %2: the bald-head model it shows is turned off").arg(effect.renderOrder).arg(effect.material));
                        continue;
                    }
                    if (!bald.isNull() && reason.contains("ProxyTextureProvider") && effect.material.contains("bald", Qt::CaseInsensitive)) {
                        line(QStringLiteral("image left out: order %1 %2: it shows the Lens's bald-head model, whose repainting is already in the camera picture")
                                 .arg(effect.renderOrder)
                                 .arg(effect.material));
                        continue;
                    }
                    ++out.imageSkipped;
                    line(QStringLiteral("image skipped: order %1 %2: %3").arg(effect.renderOrder).arg(effect.material, reason));
                }
                continue;
            }
            if (draws.meshEffects.contains(visual.component)) {
                for (const auto &effect : draws.meshEffects.value(visual.component)) {
                    reason = effect.problem;
                    GpuScene3D scene;
                    GpuMesh3D faceGeometry; // the stand-in for the tracked face, when the effect draws on it
                    const char *faceSource = nullptr; // which mesh that is, for the log
                    if (reason.isEmpty() && effect.trackedFace) {
                        if (!trackFaces) {
                            reason = QStringLiteral("The tracked face as a mesh needs face tracking.");
                        } else if (effect.trackedFaceIndex < 0 || effect.trackedFaceIndex >= faces.size()) {
                            ++out.faceAbsent;
                            continue;
                        } else if (const auto pose = estimateHeadPose(faces[effect.trackedFaceIndex], frame.size()); !pose) {
                            reason = QStringLiteral("No head pose.");
                        } else if ((faceMeshModel.isEmpty() || (faceMeshModel.own && (effect.trackedFaceIndex >= ownFits.size() ||
                                                                                    !ownFits[effect.trackedFaceIndex].valid))) &&
                                   !effect.faceSkin &&
                                   (denseFace.eyes.points.isEmpty() || tracker.meshPoints().size() != faces.size())) {
                            reason = QStringLiteral("Its mesh is the tracked eyes or mouth without the face, which needs the face mesh files from the bundle.");
                        } else {
                            const FacePoints &points = faces[effect.trackedFaceIndex];
                            // Our own mesh is fitted from the tracker's 468 points before the
                            // drawing (ownFits); without that fit there is no mesh to draw.
                            const bool meshFitted = !faceMeshModel.isEmpty() &&
                                                    (!faceMeshModel.own || (effect.trackedFaceIndex < ownFits.size() &&
                                                                            ownFits[effect.trackedFaceIndex].valid));
                            if (meshFitted) {
                                // Once a face a frame.
                                if (!faceMeshFits.contains(effect.trackedFaceIndex))
                                    faceMeshFits.insert(effect.trackedFaceIndex,
                                                        faceMeshFitFor(effect.trackedFaceIndex, points, frame.size(), pose->focal));
                                faceGeometry = fittedFaceMesh(faceMeshModel, faceMeshFits[effect.trackedFaceIndex], effect.faceSkin, effect.faceEyes,
                                                              effect.faceEyeCorners, effect.faceMouth);
                                faceSource = faceMeshModel.own ? "our own face mesh" : "the original's face mesh";
                            }
                            // Without those files: a stand-in from the tracked points.
                            // How far each point is from the camera. Points that sit on a
                            // Candide vertex take that vertex's depth under the head pose;
                            // the others take it from the nearest such points in the picture.
                            const std::array<float, 75> depth = pointDepths(points, pose->rotation, pose->translation);
                            // SNAPCAM_FACE_LAYOUT="scaleU,scaleV,shiftU,shiftV" overrides the layout, for fitting it.
                            static const FaceLayout layout = [] {
                                FaceLayout tuned = faceMeshLayout;
                                const QStringList parts = qEnvironmentVariable("SNAPCAM_FACE_LAYOUT").split(',', Qt::SkipEmptyParts);
                                if (parts.size() == 4)
                                    tuned = {parts[0].toFloat(), parts[1].toFloat(), parts[2].toFloat(), parts[3].toFloat()};
                                return tuned;
                            }();
                            if (!meshFitted) {
                                // SNAPCAM_DENSE_FLIP=1 turns the layout the other way up, for checking it.
                                static const bool denseFlip = qEnvironmentVariableIntValue("SNAPCAM_DENSE_FLIP");
                                const QList<QList<QPointF>> dense = denseFace.isEmpty() ? QList<QList<QPointF>>() : tracker.meshPoints();
                                if (dense.size() == faces.size() && effect.trackedFaceIndex < dense.size() && dense[effect.trackedFaceIndex].size() >= 468)
                                {
                                    // The face stands in front of the head's middle: its distance is the 75 points' own, on average.
                                    const float faceDepth = faceDistance(points, pose->rotation, pose->translation);
                                    faceGeometry = denseFaceGeometry(denseFace, dense[effect.trackedFaceIndex], frame.size(), pose->focal, pose->rotation,
                                                                     faceDepth, denseFlip, effect.faceEyes, effect.faceMouth, effect.faceEyeCorners, effect.faceSkin);
                                }
                                faceSource = faceGeometry.indices.isEmpty() ? "a stand-in from 75 points" : "the tracker's own mesh";
                                if (faceGeometry.indices.isEmpty() && !effect.faceSkin)
                                    reason = QStringLiteral("Its mesh is the tracked eyes or mouth without the face, which the tracker's mesh could not give.");
                                else if (faceGeometry.indices.isEmpty())
                                    faceGeometry = trackedFaceMesh(points, depth, frame.size(), pose->focal,
                                                                   effect.faceMouth ? mouthTriangles : faceTriangles, effect.faceEyes, layout);
                            }
                            // The mesh is in the tracking camera's space, which is the camera it hangs under.
                            const QMatrix4x4 cameraWorld = draws.cameras.contains(step.component) ? draws.cameras[step.component].world
                                                                                                    : effect.cameraWorld;
                            scene.model = cameraWorld;
                            scene.view = cameraWorld.inverted();
                            scene.cameraPosition = cameraWorld.map(QVector3D(0, 0, 0));
                            scene.projection.perspective(deviceFieldOfView, float(frame.width()) / frame.height(), scene.nearPlane,
                                                         scene.farPlane);
                        }
                    } else if (reason.isEmpty() && effect.headFace < 0) {
                        // An object placed in the scene, seen by this step's camera.
                        if (!draws.cameras.contains(step.component)) {
                            reason = QStringLiteral("The camera drawing it has no 3D view.");
                        } else if (draws.cameras[step.component].mover == "DeviceTracking" ||
                                   draws.cameras[step.component].mover == "WorldTracking") {
                            // A camera that follows the device or the room. A desktop camera has
                            // neither, and the original then shows nothing of what such a camera
                            // sees (twelve Lenses captured: all nearer the original without these
                            // objects than with them drawn from a camera standing still). So this
                            // is left out and is not a skip.
                            line(QStringLiteral("mesh left out: order %1 %2 (%3): its camera follows %4, which a desktop camera has not")
                                     .arg(effect.renderOrder)
                                     .arg(effect.material, effect.object, draws.cameras[step.component].mover));
                            continue;
                        } else if (!draws.cameras[step.component].mover.isEmpty()) {
                            reason = QStringLiteral("Its camera is placed by %1, which is not supported.").arg(draws.cameras[step.component].mover);
                        } else {
                            const LensCamera3D &camera = draws.cameras[step.component];
                            // A skinned mesh is already where its bones put it.
                            scene.model = effect.skin ? QMatrix4x4() : looked(effect, QMatrix4x4(), placedAt(effect.node, effect.world));
                            scene.view = camera.world.inverted();
                            scene.cameraPosition = camera.world.map(QVector3D(0, 0, 0));
                            scene.nearPlane = camera.nearPlane;
                            scene.farPlane = camera.farPlane;
                            const float aspect = float(frame.width()) / frame.height();
                            if (camera.orthographic) {
                                scene.projection.ortho(-camera.size * aspect / 2, camera.size * aspect / 2, -camera.size / 2,
                                                       camera.size / 2, camera.nearPlane, camera.farPlane);
                            } else {
                                // A camera tied to the device takes the tracking camera's lens, the
                                // one head-bound objects are drawn with; otherwise its own field of view.
                                const float fov = camera.deviceProperty != 0 ? deviceFieldOfView : camera.fov;
                                scene.projection.perspective(fov, aspect, camera.nearPlane, camera.farPlane);
                            }
                        }
                    } else if (reason.isEmpty() && !trackFaces) {
                        reason = QStringLiteral("Head-bound meshes need face tracking.");
                    } else if (reason.isEmpty()) {
                        if (effect.headFace >= faces.size()) {
                            ++out.faceAbsent;
                            continue;
                        }
                        std::optional<HeadPose> pose;
                        // SNAPCAM_HEAD_CANDIDE=1 takes the rotation from the Candide fit instead
                        // of four landmarks. An experiment: it places things no better so far.
                        static const bool fromCandide = qEnvironmentVariableIsSet("SNAPCAM_HEAD_CANDIDE");
                        if (fromCandide && effect.headFace < headFits.size() && headFits[effect.headFace].valid) {
                            // The fit's rotation, turned by headPitchOffset.
                            const CandideFit &fit = headFits[effect.headFace];
                            float values[9];
                            for (int row = 0; row < 3; ++row)
                                for (int column = 0; column < 3; ++column)
                                    values[row * 3 + column] = float(fit.rotation[row][column]);
                            static const float tuned = qEnvironmentVariableIsSet("SNAPCAM_HEAD_PITCH")
                                                           ? qEnvironmentVariable("SNAPCAM_HEAD_PITCH").toFloat()
                                                           : headPitchOffset;
                            pose = headPoseWithRotation(faces[effect.headFace], frame.size(),
                                                        QQuaternion::fromRotationMatrix(QMatrix3x3(values)) *
                                                            QQuaternion::fromAxisAndAngle(1, 0, 0, tuned));
                        } else {
                            pose = estimateHeadPose(faces[effect.headFace], frame.size());
                        }
                        // SNAPCAM_HEAD_CANDIDE=3 keeps the four-point rotation and places the head by the
                        // resting Candide model on the landmarks named in SNAPCAM_HEAD_POINTS ("0-16,27-35":
                        // landmark numbers; all of the model's when unset), in perspective. An experiment,
                        // off by default: measured against the original's pose it lands nearer on the
                        // screen for two of three frames but too close in depth (lens-engine.md, "Where
                        // the original puts a head").
                        static const bool placeByModel = qEnvironmentVariable("SNAPCAM_HEAD_CANDIDE") == "3";
                        if (placeByModel)
                            pose = estimateHeadPose(faces[effect.headFace], frame.size());
                        if (placeByModel && pose && !candide.isEmpty()) {
                            static const QList<bool> wanted = [] {
                                QList<bool> list(68, qEnvironmentVariableIsEmpty("SNAPCAM_HEAD_POINTS"));
                                for (const QString &part : qEnvironmentVariable("SNAPCAM_HEAD_POINTS").split(',', Qt::SkipEmptyParts)) {
                                    const int first = part.section('-', 0, 0).toInt(), last = part.section('-', -1).toInt();
                                    for (int i = std::max(0, first); i <= std::min(67, last); ++i)
                                        list[i] = true;
                                }
                                return list;
                            }();
                            // Least squares for the translation: t.xy + ray * t.z = -(p.xy + ray * p.z) per landmark.
                            double a[3][3] = {}, b[3] = {};
                            int used = 0;
                            for (const auto &pair : candideLandmarks()) {
                                if (pair.landmark >= 68 || !wanted[pair.landmark] || pair.vertex >= candide.vertices.size())
                                    continue;
                                const QVector3D p = pose->rotation.rotatedVector(candide.vertices[pair.vertex] * candideToHeadScale + candideToHeadOffset);
                                const QPointF pixel = (QPointF(faces[effect.headFace][pair.landmark]) - pose->center) / pose->focal;
                                const double ray[2] = {pixel.x(), -pixel.y()};
                                for (int axis = 0; axis < 2; ++axis) {
                                    double row[3] = {axis == 0 ? 1.0 : 0.0, axis == 1 ? 1.0 : 0.0, ray[axis]};
                                    const double right = -(p[axis] + ray[axis] * p.z());
                                    for (int i = 0; i < 3; ++i) {
                                        b[i] += row[i] * right;
                                        for (int j = 0; j < 3; ++j)
                                            a[i][j] += row[i] * row[j];
                                    }
                                }
                                ++used;
                            }
                            const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                                               a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
                            if (used >= 3 && std::abs(det) > 1e-12) {
                                const auto solve = [&](int column) {
                                    double m[3][3];
                                    for (int i = 0; i < 3; ++i)
                                        for (int j = 0; j < 3; ++j)
                                            m[i][j] = j == column ? b[i] : a[i][j];
                                    return (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                                            m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0])) / det;
                                };
                                pose->translation = QVector3D(float(solve(0)), float(solve(1)), float(solve(2)));
                            }
                        }
                        if (!pose) {
                            reason = QStringLiteral("No head pose.");
                        } else {
                            // The head in the camera's space, the camera in the world.
                            QMatrix4x4 head;
                            head.translate(pose->translation);
                            head.rotate(pose->rotation);
                            // SNAPCAM_HEAD_LIFT moves every head-bound object along the head's own y, for
                            // measuring whether the tracked head sits where the original's does.
                            static const float headLift = qEnvironmentVariable("SNAPCAM_HEAD_LIFT", "0").toFloat();
                            if (headLift != 0)
                                head.translate(0, headLift, 0);
                            // A Head attached to a point on the face: its origin moves there.
                            if (effect.attachment == 2) {
                                if (candide.isEmpty()) {
                                    reason = QStringLiteral("A face attachment point needs the Candide model from the bundle.");
                                } else {
                                    head.translate(attachPoint(effect.headFace, effect.attachVertex, effect.attachWeight));
                                }
                            } else if (effect.attachment == 4 || effect.attachment == 5) {
                                // An eyeball: its middle in the fitted face mesh's head space. 4 is the eye on
                                // the left of the picture (the person's right). It keeps the head's
                                // direction: the client also turns it with the gaze, which is not tracked here.
                                if (!eyeballs.valid) {
                                    // Without the original's face mesh files: the eyeball's depth is taken from where
                                    // the fitted mesh put it on the test portrait, in the tracked head's space
                                    // (3.2 to the side, 9.4 up, 6.1 forward), and its place across the picture from
                                    // the middle of the tracked eyelid points.
                                    const FacePoints &points = faces[effect.headFace];
                                    // With the tracker's own mesh: the eyeball as that mesh has it, behind the eye's ring of points.
                                    const QList<QList<QPointF>> dense = denseFace.isEmpty() ? QList<QList<QPointF>>() : tracker.meshPoints();
                                    if (dense.size() == faces.size() && effect.headFace < dense.size() && dense[effect.headFace].size() >= 468) {
                                        const QVector3D at = denseEyeballCentre(denseFace, dense[effect.headFace], frame.size(), pose->focal, pose->rotation,
                                                                                faceDistance(points, pose->rotation, pose->translation), effect.attachment == 4);
                                        head.setToIdentity();
                                        head.translate(at);
                                        head.rotate(pose->rotation);
                                    } else {
                                    const int first = effect.attachment == 4 ? 36 : 42;
                                    QPointF centre;
                                    for (int i = 0; i < 6; ++i)
                                        centre += points[size_t(first + i)] / 6;
                                    QVector3D at = head.map(QVector3D(effect.attachment == 4 ? -3.18f : 3.18f, 9.36f, 6.12f));
                                    if (at.z() < 0) {
                                        at.setX(float((centre.x() - frame.width() / 2.0) * -at.z() / pose->focal));
                                        at.setY(float(-(centre.y() - frame.height() / 2.0) * -at.z() / pose->focal));
                                    }
                                    head.setToIdentity();
                                    head.translate(at);
                                    head.rotate(pose->rotation);
                                    }
                                } else {
                                    if (!faceMeshFits.contains(effect.headFace))
                                        faceMeshFits.insert(effect.headFace,
                                                            faceMeshFitFor(effect.headFace, faces[effect.headFace], frame.size(), pose->focal));
                                    const FaceMeshFit &fit = faceMeshFits[effect.headFace];
                                    if (!fit.valid) {
                                        reason = QStringLiteral("The face mesh could not be fitted.");
                                    } else {
                                        QVector3D left, right;
                                        eyeballs.forFace(fit, faceMeshModel.expressions, left, right);
                                        head = fit.headToCamera;
                                        head.translate(effect.attachment == 4 ? right : left);
                                    }
                                }
                            }
                            // An eyeball turns to where its iris was seen: about its middle, from looking straight
                            // out of the head to the point of the ball the iris's middle is seen at. Each eye turns by its
                            // own iris (taking the mean of the two, with the other ball guessed 6.4 cm along the head's
                            // side, was farther from the original). SNAPCAM_GAZE=0 leaves them looking straight; a
                            // number sets how far they may turn, in degrees.
                            static const float gazeLimit = qEnvironmentVariable("SNAPCAM_GAZE", "35").toFloat();
                            if (reason.isEmpty() && gazeLimit > 0 && (effect.attachment == 4 || effect.attachment == 5)) {
                                const QList<QList<float>> extras = tracker.meshExtras();
                                const FacePoints &points = faces[effect.headFace];
                                const QVector3D middle = head.map(QVector3D(0, 0, 0));
                                const float ball = eyeballRadius * head.mapVector(QVector3D(1, 0, 0)).length();
                                const auto seen = [&](bool first, const QVector3D &centre) -> std::optional<QVector3D> {
                                    std::array<QPointF, 6> lids;
                                    for (int i = 0; i < 6; ++i)
                                        lids[size_t(i)] = points[size_t((first ? 36 : 42) + i)];
                                    const auto iris = extras.size() == faces.size() ? trackedIris(extras[effect.headFace], meshExpressionScores, lids) : std::nullopt;
                                    if (!iris || centre.z() >= 0)
                                        return std::nullopt;
                                    const QVector3D ray = QVector3D(float((iris->centre.x() - frame.width() / 2.0) / pose->focal),
                                                                    float(-(iris->centre.y() - frame.height() / 2.0) / pose->focal), -1).normalized();
                                    const float along = QVector3D::dotProduct(ray, centre);
                                    const float inside = along * along - centre.lengthSquared() + ball * ball;
                                    if (inside <= 0)
                                        return std::nullopt;
                                    return (ray * (along - std::sqrt(inside)) - centre).normalized();
                                };
                                if (const auto gazed = seen(effect.attachment == 4, middle)) {
                                    const QVector3D gaze = *gazed;
                                    const QVector3D straight = head.mapVector(QVector3D(0, 0, 1)).normalized();
                                    QVector3D axis;
                                    float angle = 0;
                                    QQuaternion::rotationTo(straight, gaze).getAxisAndAngle(&axis, &angle);
                                    QMatrix4x4 turned;
                                    turned.translate(middle);
                                    turned.rotate(std::min(angle, gazeLimit), axis);
                                    turned.translate(-middle);
                                    head = turned * head;
                                    line(QStringLiteral("eyeball turned: %1 by %2 degrees").arg(effect.object).arg(double(angle), 0, 'f', 1));
                                }
                            }
                            scene.model = effect.skin ? effect.cameraWorld * head : looked(effect, effect.cameraWorld * head, placedAt(effect.node, effect.toHead));
                            scene.view = effect.cameraWorld.inverted();
                            scene.cameraPosition = effect.cameraWorld.map(QVector3D(0, 0, 0));
                            // The tracking camera's lens: its focal length in pixels gives the field of view.
                            const float fov = float(2 * qRadiansToDegrees(std::atan(frame.height() / (2 * pose->focal))));
                            scene.projection.perspective(fov, float(frame.width()) / frame.height(), scene.nearPlane, scene.farPlane);
                        }
                    }
                    if (reason.isEmpty()) {
                        scene.space = effect.space;
                        scene.directional = draws.lights.directional;
                        scene.points = draws.lights.points;
                        scene.ambient = draws.lights.ambient;
                        scene.hasEnvironment = draws.lights.hasEnvironment;
                        scene.envDiffuse = draws.lights.envDiffuse;
                        scene.envSpecular = draws.lights.envSpecular;
                        scene.envExposure = draws.lights.envExposure;
                        scene.envRotation = draws.lights.envRotation;
                        bool drawn = false;
                        if (effect.trackedFace) {
                            drawn = runner.drawMesh3D(effect.passes, faceGeometry, scene, time, reason);
                        } else if (effect.skin) {
                            QList<QMatrix4x4> bones;
                            for (qsizetype bone = 0; bone < effect.boneNodes.size(); ++bone) {
                                const int node = effect.boneNodes[bone];
                                // A bone with no object: its part of the mesh stays as made, under the visual's own object.
                                if (node < 0 && bone < effect.skin->inverseBind.size())
                                    bones.append(placedAt(effect.node, effect.headFace >= 0 ? effect.toHead : effect.world) *
                                                 effect.skin->inverseBind[bone].inverted());
                                else
                                    bones.append(placedAt(node, QMatrix4x4()));
                            }
                            drawn = runner.drawMesh3D(effect.passes, skinLensMesh(*effect.mesh, *effect.skin, bones), scene, time, reason);
                        } else {
                            drawn = runner.drawMesh3D(effect.passes, *effect.mesh, scene, time, reason);
                        }
                        if (drawn) {
                            ++out.meshDrawn;
                            line(QStringLiteral("mesh drawn: order %1 %2 (%3)%4")
                                     .arg(effect.renderOrder)
                                     .arg(effect.material, effect.object,
                                          faceSource ? QStringLiteral(", on the tracked face: %1").arg(faceSource) : QString()));
                            continue;
                        }
                    }
                    ++out.meshSkipped;
                    line(QStringLiteral("mesh skipped: order %1 %2 (%3): %4")
                             .arg(effect.renderOrder)
                             .arg(effect.material, effect.object, reason));
                }
                continue;
            }
            if (trackFaces && draws.stretchEffects.contains(visual.component)) {
                const LensStretchEffect &effect = draws.stretchEffects[visual.component];
                reason = effect.problem;
                if (reason.isEmpty() && candide.isEmpty())
                    reason = QStringLiteral("Face stretch needs the Candide model from the bundle.");
                if (reason.isEmpty() && (effect.faceIndex < 0 || effect.faceIndex >= faceFits.size() || !faceFits[effect.faceIndex].valid)) {
                    ++out.faceAbsent;
                    continue;
                }
                if (reason.isEmpty()) {
                    // Each held vertex where it is and where the Lens moves it: the model's units through the fitted pose.
                    const CandideFit &fit = faceFits[effect.faceIndex];
                    // The features at the weights scripts gave them, where they gave any.
                    const QList<QVector3D> stored = effect.weighted(scriptStretchWeights(scriptState).value(effect.component));
                    QList<StretchHold> held;
                    for (qsizetype i = 0; i < stored.size() && i < fit.vertices.size(); ++i)
                        if (effect.control.value(i) > 0)
                            held.append({fit.vertices[i], fit.vertices[i] + fit.project(stored[i]) - fit.translation, effect.control[i]});
                    // Two stretches in a Lens are drawn one after the other, each over the last one's picture.
                    const StretchGrid grid = stretchGrid(held, fit.scale, frame.size());
                    const bool drawn = runner.warpGrid(grid.vertices, grid.columns, grid.rows, reason);
                    if (drawn) {
                        ++out.stretchDrawn;
                        line(QStringLiteral("stretch drawn: order %1 %2").arg(effect.renderOrder).arg(effect.object));
                        continue;
                    }
                }
                ++out.stretchSkipped;
                line(QStringLiteral("stretch skipped: order %1 %2: %3").arg(effect.renderOrder).arg(effect.object, reason));
                continue;
            }
            if (trackFaces && draws.eyeColorEffects.contains(visual.component)) {
                // SNAPCAM_IRIS: 0 leaves the irises where the eyelids and the eyeballs put them, 1 (as it
                // is without it) takes the seen iris's middle, 2 its size too.
                static const int irisMode = qEnvironmentVariable("SNAPCAM_IRIS", "1").toInt();
                const QList<QList<float>> extras = irisMode ? tracker.meshExtras() : QList<QList<float>>();
                const auto irisSeen = [&](int face, const std::array<QPointF, 6> &lids) -> std::optional<TrackedIris> {
                    if (extras.size() != faces.size() || face >= extras.size())
                        return std::nullopt;
                    return trackedIris(extras[face], meshExpressionScores, lids);
                };
                for (const auto &effect : draws.eyeColorEffects.value(visual.component)) {
                    reason = effect.problem;
                    if (reason.isEmpty() && (effect.faceIndex < 0 || effect.faceIndex >= faces.size())) {
                        ++out.faceAbsent;
                        continue;
                    }
                    // Without the original's face mesh files the iris is placed from the tracked eyelid points
                    // alone: at their middle, a fifth of the eye's width in radius (an iris is about 12 mm
                    // across, an eye opening about 29).
                    if (reason.isEmpty() && !eyeballs.valid) {
                        const FacePoints &points = faces[effect.faceIndex];
                        bool drawn = false;
                        for (int eye = 0; eye < 2; ++eye) {
                            if (effect.eyeIndex != 2 && effect.eyeIndex != eye)
                                continue;
                            std::array<QPointF, 6> lids;
                            QPointF centre;
                            for (int i = 0; i < 6; ++i) {
                                lids[size_t(i)] = points[size_t((eye == 0 ? 36 : 42) + i)];
                                centre += lids[size_t(i)] / 6;
                            }
                            const QPointF across = lids[3] - lids[0];
                            double radius = 0.2 * std::hypot(across.x(), across.y());
                            // Where the landmark model saw the iris, the picture goes there: it follows the gaze.
                            if (const auto iris = irisSeen(effect.faceIndex, lids)) {
                                centre = iris->centre;
                                if (irisMode == 2)
                                    radius = iris->radius;
                            }
                            const GpuMesh mesh = irisMesh(centre, radius, effect.inner, effect.outer, lids, frame.size());
                            if (!mesh.indices.isEmpty() && runner.drawMesh(effect.passes, mesh, time, reason))
                                drawn = true;
                        }
                        if (drawn) {
                            line(QStringLiteral("eye colour drawn: order %1 %2 (placed from the eyelid points)").arg(effect.renderOrder).arg(effect.material));
                            continue;
                        }
                        if (reason.isEmpty())
                            reason = QStringLiteral("The eyes could not be placed.");
                        line(QStringLiteral("eye colour skipped: order %1 %2: %3").arg(effect.renderOrder).arg(effect.material, reason));
                        continue;
                    }
                    const auto pose = reason.isEmpty() ? estimateHeadPose(faces[effect.faceIndex], frame.size()) : std::nullopt;
                    if (reason.isEmpty() && !pose)
                        reason = QStringLiteral("No head pose.");
                    if (reason.isEmpty()) {
                        const FacePoints &points = faces[effect.faceIndex];
                        if (!faceMeshFits.contains(effect.faceIndex))
                            faceMeshFits.insert(effect.faceIndex, faceMeshFitFor(effect.faceIndex, points, frame.size(), pose->focal));
                        const FaceMeshFit &fit = faceMeshFits[effect.faceIndex];
                        bool drawn = false;
                        // The iris is taken to sit at the front of the eyeball, looking straight
                        // out of the head: the client follows the pupil, which is not tracked here.
                        for (int eye = 0; fit.valid && eye < 2; ++eye) {
                            if (effect.eyeIndex != 2 && effect.eyeIndex != eye)
                                continue;
                            // Eye 0 is the one on the left of the picture: the person's right.
                            QVector3D left, right;
                            eyeballs.forFace(fit, faceMeshModel.expressions, left, right);
                            const QVector3D middle = eye == 0 ? right : left;
                            const QVector3D front = fit.headToCamera.map(middle + QVector3D(0, 0, eyeballRadius));
                            if (front.z() >= 0)
                                continue;
                            QPointF centre(frame.width() / 2.0 + pose->focal * front.x() / -front.z(),
                                           frame.height() / 2.0 - pose->focal * front.y() / -front.z());
                            const double scale = fit.headToCamera.mapVector(QVector3D(1, 0, 0)).length();
                            double radius = pose->focal * irisRadius * scale / -front.z();
                            std::array<QPointF, 6> lids;
                            for (int i = 0; i < 6; ++i)
                                lids[size_t(i)] = points[size_t((eye == 0 ? 36 : 42) + i)];
                            if (const auto iris = irisSeen(effect.faceIndex, lids)) {
                                centre = iris->centre;
                                if (irisMode == 2)
                                    radius = iris->radius;
                            }
                            const GpuMesh mesh = irisMesh(centre, radius, effect.inner, effect.outer, lids, frame.size());
                            if (!mesh.indices.isEmpty() && runner.drawMesh(effect.passes, mesh, time, reason))
                                drawn = true;
                        }
                        if (drawn) {
                            line(QStringLiteral("eye colour drawn: order %1 %2").arg(effect.renderOrder).arg(effect.material));
                            continue;
                        }
                        if (reason.isEmpty())
                            reason = QStringLiteral("The eyes could not be placed.");
                    }
                    line(QStringLiteral("eye colour skipped: order %1 %2: %3").arg(effect.renderOrder).arg(effect.material, reason));
                }
                continue;
            }
            if (trackFaces && visual.type == "Component.FaceInsetVisual" && draws.insetEffects.contains(visual.component)) {
                LensInsetEffect effect = draws.insetEffects[visual.component];
                reason.clear();
                // The face a script chose, where one did.
                for (auto &write : scriptState.writes) {
                    if (write.kind == "property" && write.name == "faceIndex" && write.target == effect.component && write.value.isDouble()) {
                        effect.faceIndex = write.value.toInt();
                        write.applied = true;
                    }
                    if (write.kind == "property" && write.name == "faceRegionIndices" && write.target == effect.component &&
                        write.value.isArray()) {
                        effect.outline.clear();
                        for (const auto &index : write.value.toArray())
                            effect.outline.append(index.toInt());
                        write.applied = true;
                    }
                }
                const QList<int> outline = effect.outline.isEmpty() ? faceInsetOutline(effect.region) : effect.outline;
                const int node = draws.rig.byUid.value(effect.objectUid, -1);
                if (outline.isEmpty()) {
                    reason = QStringLiteral("Face region %1 is not supported.").arg(effect.region);
                } else if (node < 0 || node >= placed.size() || !draws.cameras.contains(step.component)) {
                    reason = QStringLiteral("Its place in the scene is not known.");
                } else if (effect.faceIndex < 0 || effect.faceIndex >= faces.size() || effect.faceIndex >= faceFits.size() ||
                           !faceFits[effect.faceIndex].valid) {
                    ++out.faceAbsent;
                    continue;
                }
                // Under a Head, the rig's matrix is in that head's space.
                QMatrix4x4 world = reason.isEmpty() ? placed[node] : QMatrix4x4();
                bool headAbsent = false;
                for (int above = node; reason.isEmpty() && above >= 0; above = draws.rig.nodes[above].parent) {
                    if (!draws.rig.nodes[above].head)
                        continue;
                    const auto binding = std::find_if(draws.heads.cbegin(), draws.heads.cend(), [&](const LensHeadBinding &head) {
                        return head.object == draws.rig.nodes[above].uid;
                    });
                    // A Head for a face that is not in the picture: nothing to draw, nothing wrong.
                    if (binding != draws.heads.cend() && binding->faceIndex >= faces.size()) {
                        headAbsent = true;
                        break;
                    }
                    const auto pose = binding == draws.heads.cend() || binding->faceIndex < 0 || binding->faceIndex >= faces.size()
                                          ? std::optional<HeadPose>()
                                          : estimateHeadPose(faces[binding->faceIndex], frame.size());
                    if (!pose || (binding->attachment != 0 && binding->attachment != 2) || (binding->attachment == 2 && candide.isEmpty())) {
                        reason = QStringLiteral("The Head above it could not be placed.");
                        break;
                    }
                    QMatrix4x4 head;
                    head.translate(pose->translation);
                    head.rotate(pose->rotation);
                    if (binding->attachment == 2)
                        head.translate(attachPoint(binding->faceIndex, binding->attachVertex, binding->attachWeight));
                    world = binding->cameraWorld * head * world;
                    break;
                }
                if (headAbsent) {
                    ++out.faceAbsent;
                    continue;
                }
                if (reason.isEmpty()) {
                    const QList<QPointF> &fitted = faceFits[effect.faceIndex].vertices;
                    QList<QPointF> points;
                    for (int index : outline)
                        if (index < fitted.size())
                            points.append(fitted[index]);
                    const FaceInsetMesh mesh = buildFaceInset(points, frame.size(), effect.subdivided, effect.contraction, effect.expansion,
                                                              effect.scaleFactor);
                    const LensCamera3D &camera = draws.cameras[step.component];
                    const float aspect = float(frame.width()) / frame.height();
                    QMatrix4x4 projection;
                    if (camera.orthographic)
                        projection.ortho(-camera.size * aspect / 2, camera.size * aspect / 2, -camera.size / 2, camera.size / 2,
                                         camera.nearPlane, camera.farPlane);
                    else
                        projection.perspective(camera.deviceProperty != 0 ? deviceFieldOfView : camera.fov, aspect, camera.nearPlane,
                                               camera.farPlane);
                    const QMatrix4x4 toClip = projection * camera.world.inverted() * world;
                    // One unit of the inset is picture height / (2 * scaleFactor) pixels.
                    const float perPixel = 2 * effect.scaleFactor / frame.height();
                    QList<float> vertices;
                    for (qsizetype i = 0; i < mesh.offsets.size(); ++i) {
                        const QPointF offset = mesh.offsets[i], from = mesh.centre + offset;
                        const QVector4D clip = toClip * QVector4D(float(offset.x()) * perPixel * (effect.flipX ? -1 : 1),
                                                                  float(-offset.y()) * perPixel * (effect.flipY ? -1 : 1), 0, 1);
                        const float wClip = clip.w() != 0 ? clip.w() : 1;
                        vertices << clip.x() / wClip << clip.y() / wClip << float(from.x() / frame.width()) << float(from.y() / frame.height())
                                 << mesh.fade[i];
                    }
                    if (!mesh.valid())
                        reason = QStringLiteral("The region has no outline in this picture.");
                    else if (runner.drawInset(vertices, mesh.indices, reason))
                        line(QStringLiteral("inset drawn: order %1 %2").arg(effect.renderOrder).arg(effect.object));
                }
                if (!reason.isEmpty()) {
                    ++out.skipped;
                    line(QStringLiteral("inset skipped: order %1 %2: %3").arg(effect.renderOrder).arg(effect.object, reason));
                }
                continue;
            }
            if (trackFaces && visual.type == "Component.LiquifyVisual" && !draws.liquify.isEmpty()) {
                // The engine applies a camera's liquify points in one pass; so does this,
                // at the first of them. Points are placed as the CPU renderer places them.
                if (liquified)
                    continue;
                liquified = true;
                QList<std::array<float, 4>> points;
                // Radius and intensity as scripts set them, where they set any.
                const auto scripted = scriptLiquify(scriptState);
                for (const LiquifyPoint &stored : std::as_const(draws.liquify)) {
                    LiquifyPoint point = stored;
                    if (const auto set = scripted.constFind(point.component); set != scripted.cend()) {
                        if (!std::isnan(set->first))
                            point.radius = float(set->first);
                        if (!std::isnan(set->second))
                            point.coefficient = float(set->second);
                    }
                    if (point.faceIndex < 0 || point.faceIndex >= faces.size() || point.coefficient == 1 || !(point.coefficient > 0) ||
                        points.size() >= 8)
                        continue;
                    const FacePoints &face = faces[point.faceIndex];
                    const QPointF leftEye = (face[36] + face[39]) / 2, rightEye = (face[42] + face[45]) / 2;
                    QPointF center = point.anchor == LiquifyPoint::Anchor::LeftEye    ? leftEye
                                     : point.anchor == LiquifyPoint::Anchor::RightEye ? rightEye
                                     : point.anchor == LiquifyPoint::Anchor::Nose     ? face[29]
                                                                                      : face[66];
                    if (point.anchor == LiquifyPoint::Anchor::Other) {
                        // Any other point of the face: on the face model as fitted to this picture.
                        if (point.faceIndex >= faceFits.size() || !faceFits[point.faceIndex].valid)
                            continue;
                        const QList<QPointF> &fitted = faceFits[point.faceIndex].vertices;
                        center = {};
                        bool inside = true;
                        for (size_t i = 0; i < 3; ++i) {
                            if (point.weights[i] == 0)
                                continue;
                            inside = inside && point.vertices[i] < fitted.size();
                            if (inside)
                                center += fitted[point.vertices[i]] * double(point.weights[i]);
                        }
                        if (!inside)
                            continue;
                    }
                    // Radii are in centimetres; the eyes are taken to be 6.28 cm apart.
                    const double radius = point.radius * std::hypot(rightEye.x() - leftEye.x(), rightEye.y() - leftEye.y()) / 6.28;
                    if (radius > 0)
                        points.append({float(center.x()), float(center.y()), float(radius * radius), (point.coefficient - 1) * 0.5f});
                }
                if (points.isEmpty()) {
                    ++out.faceAbsent;
                } else if (runner.liquify(points, reason)) {
                    out.liquifyPoints += int(points.size());
                    line(QStringLiteral("liquify drawn: %1 of %2 point(s)").arg(points.size()).arg(draws.liquifyComponents));
                } else {
                    line(QStringLiteral("liquify skipped: %1").arg(reason));
                }
                continue;
            }
            if (visual.type != "Component.PostEffectVisual") {
                ++pending[visual.type];
                continue;
            }
            for (const auto &effect : draws.postEffects.value(visual.component)) {
                reason = effect.problem;
                if (reason.isEmpty() && runner.drawPostEffect(effect.passes, time, reason)) {
                    ++out.drawn;
                    line(QStringLiteral("drawn: order %1 %2").arg(effect.renderOrder).arg(effect.material));
                    continue;
                }
                ++out.skipped;
                line(QStringLiteral("skipped: order %1 %2: %3").arg(effect.renderOrder).arg(effect.material, reason));
            }
        }
        if (!maskImage.isNull() && !runner.endMask(maskImage, maskInverted, reason))
            line("camera mask failed: " + reason);
    }
    runner.setSecondOutput({});
    if (wantLines) {
        for (const auto &name : runner.unsetUniforms())
            line("  unset uniform: " + name);
        for (auto it = pending.cbegin(); it != pending.cend(); ++it)
            line(QStringLiteral("pending: %1 %2").arg(it.value()).arg(it.key()));
        if (!plan.unseen.isEmpty())
            line(QStringLiteral("unseen: %1 visual(s) on no camera layer").arg(plan.unseen.size()));
    }
    // Read before the output: only a preview some camera drew into is one.
    if (!plan.preview.isEmpty() && plan.targets.contains(plan.preview)) {
        QString previewError;
        out.preview = runner.endFrame(plan.preview, previewError, true);
        // SNAPCAM_SAVE_PREVIEW=<png> keeps the last one, for comparing with the original's window.
        static const QByteArray keep = qgetenv("SNAPCAM_SAVE_PREVIEW");
        if (!keep.isEmpty() && !out.preview.isNull())
            out.preview.save(QString::fromLocal8Bit(keep), "PNG");
    }
    const QImage result = runner.endFrame(plan.output, error, true);
    runner.release();
    out.drawMs = clock.nsecsElapsed() / 1e6;
    return result;
}
