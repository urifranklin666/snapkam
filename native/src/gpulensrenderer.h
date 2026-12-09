#pragma once

#include "baldhead.h"
#include "ownfacefit.h"
#include "bodytracker.h"
#include "headpose.h"
#include "headregressor.h"
#include "dnnmodel.h"
#include "densefacemesh.h"
#include "candidefit.h"
#include "faceevents.h"
#include "facemeshfit.h"
#include "lenssound.h"
#include "lenshint.h"
#include "lensphoto.h"
#include "facemesh.h"
#include "facetracker.h"
#include "gpupass.h"
#include "lensmaterial.h"
#include "lensscript.h"

#include <QHash>
#include <QImage>
#include <QStringList>
#include <functional>
#include <memory>
#include <mutex>
#include <future>
#include <memory>
#include <optional>

// How a Lens is drawn on the GPU. The same settings serve the single-frame
// command and the live camera path.
struct GpuLensOptions {
    QString coreResources; // CoreResources.bundle directory
    // A Lens can carry its own neutral face mesh at FaceMesh/face_mesh_uv.obj;
    // the studio puts the photo's personalised mesh there.
    QString faceMeshPath;
    // A Lens can carry the eye/eye-corner/mouth pieces at FaceMesh/face_mesh_patches.obj.
    QString facePatchesPath;
    QString faceModel;     // dlib predictor; empty draws no face effects
    // New faces are searched for on a copy scaled down to this width (0 searches
    // the frame as it is). Landmarks are always read from the frame itself.
    int trackingWidth = 0;
    // When set, faces are followed with the face mesh model served by this
    // program (tools/face_landmarks.py --serve); the dlib model still finds them.
    QString landmarkProgram;
    int landmarkWaitMs = 0; // wait this long for the helper before the first frame (a still picture has no later frames)
    QStringList landmarkArguments;
    // With the mesh model: a face detector helper (tools/face_detector.py --serve)
    // in place of the dlib detector.
    QString detectorProgram;
    QStringList detectorArguments;
    // The body landmark helper (tools/pose_landmarks.py), started when the Lens has
    // ObjectTracking3D; bodyWaitMs is how long the first frame waits for its model.
    QString bodyProgram;
    QStringList bodyArguments;
    int bodyWaitMs = 0;
    bool runScripts = false;
    int scriptTimeoutMs = 10000;
    // What a script that does not return does. Duktape cannot be interrupted
    // here, so either the process ends (single-frame command) or the scripts
    // are abandoned on a detached thread and the Lens goes on without them.
    bool endProcessOnScriptTimeout = false;
    // Segmentation masks by kind ("body", "background"), white inside.
    QHash<QString, QImage> masks;
    // The same for the newest hair mask, which replaces masks["hair"].
    std::function<QImage()> liveHairMask;
    // When set, called each frame after face tracking for the newest body mask;
    // a non-null answer replaces masks["body"]. Lets a live mask be made while
    // the faces are tracked.
    std::function<QImage()> liveBodyMask;
    // A live camera: a Lens's own model (the bald head) need not answer for this very frame. The
    // newest answer there is is used while the next is worked out beside the drawing, so the
    // model's time is not added to every frame. Off, each new picture waits for its own answer.
    bool modelsMayLag = false;
    // Material values set by hand, applied after the scripts' own.
    struct Assignment {
        QString material, property;
        QList<float> values;
    };
    QList<Assignment> assignments;
    // When set, these replace the tracked face points.
    bool overrideFaces = false;
    QList<FacePoints> faces;
};

// What happened in one frame. `lines` is the per-camera account the
// single-frame command prints.
struct GpuLensReport {
    QStringList lines;
    int drawn = 0, skipped = 0;
    int faceDrawn = 0, faceSkipped = 0, faceAbsent = 0;
    int imageDrawn = 0, imageSkipped = 0;
    int meshDrawn = 0, meshSkipped = 0;
    int stretchDrawn = 0, stretchSkipped = 0;
    int liquifyPoints = 0; // liquify points applied
    int assigned = 0;
    bool maskSkipped = false;
    // The Candide model fitted to each face (empty without the model).
    QList<CandideFit> headFits;
    // Where the frame's time went, in milliseconds.
    double scriptMs = 0, resolveMs = 0, trackMs = 0, maskMs = 0, drawMs = 0;
    // The Lens's picture for its wearer's own screen, when the scene names one apart from its
    // output: the same picture with the Lens's controls drawn over it. Null otherwise.
    QImage preview;
    QList<FacePoints> faces;
};

// Draws a Lens archive frame by frame with the archive's own shaders: render
// plan, post effects, face effects, screen quads, camera masks and scripts.
// Render targets, the script heap, compiled shaders and uploaded textures
// persist between frames.
//
// render() may be called from different threads, one call at a time: it binds
// the GL context on entry and releases it on return.
class GpuLensRenderer {
public:
    GpuLensRenderer();
    ~GpuLensRenderer();
    bool load(const QByteArray &archive, const GpuLensOptions &options, double time, QString &error);
    // `frame` must already have the output size. Returns a null image on failure.
    QImage render(const QImage &frame, double time, GpuLensReport *report, QString &error);
    void resetTracking();
    // A tap on the picture at (x, y), each from 0 to 1, y from the top. May be
    // called from another thread than render(); the scripts get it with the next frame.
    void tap(QPointF position);
    // A raw touch: phase 0 starts, 1 moves, 2 ends.
    void touch(QPointF position, int phase);
    // Sounds the scripts asked for since the last call (see lenssound.h).
    QList<LensSound> takeSounds();
    // Whether the Lens's materials take a picture from the user (ImagePicker).
    bool needsPhoto() const { return imagePicker; }
    // The person's pose this frame, when the Lens tracks a body.
    const BodyPose &bodyPose() const { return body; }
    // The picture the user chose for a texture; an empty one clears it and the next frame re-resolves.
    void setPickedImage(const QString &texture, const QImage &image);
    // Hint captions the scripts asked for since the last call (see lenshint.h).
    QList<LensHint> takeHints();
    // Picture-picker requests the scripts asked for since the last call (see lensphoto.h).
    QList<LensPhotoRequest> takePhotos();
    // Tell the script the user chose a picture for this texture.
    void imagePicked(const QString &texture);
    // Mask kinds the cameras of the last drawn frame asked for.
    QStringList maskKinds() const;
    QString rendererName() const { return runner.renderer(); }
    bool tracksFaces() const { return trackFaces; }
    QString trackingSummary() const { return tracker.summary(); }
    QStringList takeTrackingEvents() { return tracker.takeEvents(); }
    const CandideModel &candideModel() const { return candide; }
    // Counts and timings of the last frame drawn without a report of its own (no lines).
    const GpuLensReport &last() const { return lastReport; }
    // Script outcomes so far. Empty when scripts are off.
    const LensScriptResult &scripts() const { return scriptState; }
    // Set when scripts were abandoned after a timeout.
    QString scriptProblem;

private:
    bool guarded(const std::function<bool(QString &)> &call, QString &error);
    bool prepare(double time, QString &error);
    // The tracked face as the face mesh's fit: our own basis's fit (ownFits) when
    // the mesh is ours, else the original's network on its 68 landmarks.
    FaceMeshFit faceMeshFitFor(int index, const FacePoints &points, QSize frame, double focal) const;

    QByteArray archive;
    // The Lens's bald-head model, read when first wanted; `baldModelProblem` says why it cannot be run.
    std::shared_ptr<dnn::Model> baldModel = std::make_shared<dnn::Model>();
    // With modelsMayLag: the newest answers, a face each, and the ones being worked out.
    QList<dnn::Tensor> baldAnswers;
    std::future<QList<dnn::Tensor>> baldJob;
    // Models scripts built, by archive member, and the numbers they gave last, by component and output.
    QHash<QString, std::shared_ptr<dnn::Model>> scriptModels;
    QHash<QString, QHash<QString, QList<float>>> modelNumbers;
    QHash<QString, QString> scriptModelProblems;
    // One run of a script-built model: what it is, the numbers its script gave and its face's square.
    struct ScriptModelJob {
        LensDrawList::Model wanted;
        std::shared_ptr<dnn::Model> model;
        QHash<QString, QList<float>> numbers;
        baldhead::Square square;
    };
    // What the last finished runs gave: pictures by key, numbers by component and output, and what to report.
    struct ScriptModelAnswers {
        bool made = false;
        QHash<QString, QImage> pictures;
        QHash<QString, QHash<QString, QList<float>>> numbers;
        QStringList lines;
    };
    ScriptModelAnswers scriptModelAnswers;
    std::future<ScriptModelAnswers> scriptModelJob;
    QString baldModelProblem;
    bool baldModelRead = false;
    // The last picture it repainted and what it was made from: a still is repainted once.
    QImage baldFrom, baldMade;
    QList<QList<QPointF>> baldFaces;
    GpuLensOptions options;
    GpuPassRunner runner;
    FaceTracker tracker;
    bool trackFaces = false;
    QList<Triangle> faceTriangles, mouthTriangles;
    // Shared with a detached thread if a script never returns.
    std::shared_ptr<LensScriptHost> host;
    LensScriptResult scriptState;
    CandideModel candide;       // the original's face model, when its file is there
    FaceMeshModel faceMeshModel;     // the original's face mesh and the network that fits it, when their files are there
    FaceMeshFitter faceFitter;
    EyeballCentres eyeballs;
    HeadRegressor headRegressor;
    bool poseFromRegressor = false; // the original's head fit gives the poses
    // Our own face basis (ownfacefit.h), where the bundle has it: each tracked face fitted with it
    // once a frame. It gives the head's pose when the original's fit is not there.
    OwnFaceBasis ownBasis;
    bool poseFromBasis = false;
    QList<OwnFaceState> ownStates;
    QList<OwnFaceFit> ownFits;
    // Each Candide vertex on the basis's face: three of its points and their weights, and what is left
    // to the vertex from there (basis space). Made when both are loaded; with it a fitted face gives
    // the Candide model's vertices for that person and expression (`basisCandide`, a list a face,
    // in the model's own units, empty for a face without a fit).
    struct BasisPlace {
        std::array<int, 3> points{};
        std::array<float, 3> weights{};
        QVector3D rest;
    };
    QList<BasisPlace> candideOnBasis;
    QList<QList<QVector3D>> basisCandide;
    // The frame's poses by a face's first point, for the pose source (it is asked by the points).
    std::shared_ptr<QList<std::pair<QPointF, HeadPose>>> basisPoses = std::make_shared<QList<std::pair<QPointF, HeadPose>>>();
    DenseFaceMesh denseFace; // our own tracked mesh's layout, when the original's files are absent
    QList<CandideFit> headFits; // last frame's, by face
    LensDrawList base;  // as resolved from the archive
    LensResolveCache resolveCache;
    LensDrawList draws; // `base` with script writes and hand-set values
    bool resolved = false;
    QHash<QString, bool> resolvedEnabled;
    QHash<QString, QString> resolvedMasks;
    LensSceneWrites resolvedWrites;
    // Draw lists already resolved, most recent first: an animated Lens comes
    // back to the same states every loop of its textures.
    struct Resolved {
        QHash<QString, bool> enabled;
        QHash<QString, QString> masks;
        LensSceneWrites writes;
        QList<int> animation;
        LensDrawList draws;
    };
    QList<Resolved> resolvedLists;
    int assigned = 0;
    QHash<QString, QList<QVector3D>> trackedPoints; // each head's face-model points, alongside trackedHeads
    QHash<QString, std::pair<QVector3D, QQuaternion>> trackedHeads; // by scene object, decided this frame for the scripts at the next
    std::optional<QList<QList<QPointF>>> trackedFaces; // each face's points from 0 to 1, for the scripts at the next frame
    QList<FaceEventDetector> faceDetectors;        // by face index
    QList<std::pair<QString, int>> faceEventQueue; // decided this frame, for the scripts at the next
    std::mutex tapMutex;
    QList<QPointF> taps; // waiting for the next frame
    QList<std::pair<QPointF, int>> touches; // and raw touches, by phase
    // Sounds the scripts asked for, and the tracks already read from the archive.
    std::mutex soundMutex;
    QList<LensSound> sounds;
    QList<LensHint> hints;
    QList<LensPhotoRequest> photos;
    QList<QString> pickedPhotos; // textures whose picture the app chose, for the next prepare
    bool imagePicker = false;
    int resolvedPicked = -1;
    bool bodyNeeded = false;
    BodyTracker bodyTracker;
    BodyPose body;
    QHash<QString, QByteArray> soundTracks;
    void drainAudio();
    GpuLensReport lastReport;
    double scriptMs = 0, resolveMs = 0;
    double lastScriptTime = -1;
};
