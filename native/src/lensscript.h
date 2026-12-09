#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonValue>
#include <QList>
#include <QQuaternion>
#include <QVector3D>
#include <QPointF>
#include <QString>
#include <QStringList>
#include "lenshint.h"
#include "lensphoto.h"

#include <functional>

struct LensDrawList;
struct LensSceneWrites;

// A `.ls` member is a version word (2) and the UTF-8 script XORed with a
// repeating 32-byte key. Returns the source, or an empty array when the bytes
// are not such a script. Plain `.js` members need no decoding.
QByteArray decodeLensScript(const QByteArray &data);

// One enabled ScriptComponent and what happened when its sources ran.
struct LensScriptRun {
    QString component; // UID of the ScriptComponent
    QString object;    // name of the owning scene object
    QStringList sources;
    // Empty when every source ran to the end. Otherwise the first error, which
    // names the Lens API member this host does not provide when that was the cause.
    QString error;
    // Event types the script bound that this host never fires (TapEvent,
    // TouchStartEvent, ...). Such a script has behavior this host does not show.
    QStringList waiting;
    QStringList prints;
};

// A property a script assigned on a scene item.
struct LensScriptWrite {
    // "componentPass": `name` on the main pass of visual component `target`.
    // "materialPass": `name` on the first pass of material asset `target`.
    // "property": `name` on component, scene object or asset `target`.
    // "stretch": the weight of feature `name` of FaceStretchVisual `target`.
    // "mixer": layer `name` of AnimationMixer `target`: its weight, whether it plays (1 or 0) and its place in seconds.
    // "transform": the local "position", "rotation" (w, x, y, z) or "scale" of scene object `target`.
    QString kind;
    QString target; // UID
    QString type;   // for example "Component.Image"
    QString name;
    QJsonValue value; // number, bool, string, array of numbers, or {"ref": uid}
    QString material; // for pass writes: UID of the material whose pass changes
    bool applied = false;
};

// A sound a script asked for: its component, the archive member holding the
// track, what to do (play, stop, pause, resume, volume), and the component's
// volume and loop setting. The app turns these into playback.
struct LensAudioAction {
    QString component;
    QString path;
    QString action;
    float volume = 1;
    bool loop = false;
};

struct LensScriptResult {
    QList<LensScriptRun> runs;
    QList<LensScriptWrite> writes;
};

// A Lens's scripts in a Duktape heap that lives across frames.
//
// start() runs the sources each enabled ScriptComponent includes or binds to
// OnAwake/TurnOn/OnStart, then the OnStartEvent and TurnOnEvent callbacks they
// registered. update() is one frame: UpdateEvent callbacks, DelayedCallbackEvents
// that are due, then LateUpdateEvent. tap() fires the touch and tap events.
// Other events never fire.
//
// The host provides script inputs, vec2/vec3/vec4, print, getTime, and a
// small part of the component, scene object and material API. Any other
// member throws, so a script either runs with known semantics or is reported
// as failed; a failed script gets no further callbacks. `loadSource` returns
// the bytes of an archive member.
//
// Scripts come from the archive and are not trusted. The heap has no file or
// network access and a memory cap, but a script can loop forever: callers
// that need a time limit must provide one (see --run-scripts in main.cpp).
class LensScriptHost {
public:
    LensScriptHost();
    ~LensScriptHost();
    LensScriptHost(const LensScriptHost &) = delete;
    LensScriptHost &operator=(const LensScriptHost &) = delete;
    bool start(const QJsonArray &records, const std::function<QByteArray(const QString &)> &loadSource, double time,
               QString &error);
    bool update(double time, double delta, QString &error);
    // A tap on the picture at (x, y), each from 0 to 1, y from the top: fires
    // TouchStartEvent, TouchEndEvent and TapEvent callbacks.
    bool tap(double x, double y, QString &error);
    // A raw touch: phase 0 starts, 1 moves, 2 ends. Fires TouchStartEvent,
    // TouchMoveEvent or TouchEndEvent and the touch components' matching handlers.
    bool touch(int phase, double x, double y, QString &error);
    // A face event ("MouthOpenedEvent", "FaceFoundEvent" ...) for the face with this index:
    // fires the callbacks bound to it whose `faceIndex` (0 unless a script set it) is that face.
    bool faceEvent(const QString &type, int faceIndex, QString &error);
    // Where tracking has put scene objects (tracked heads), by object UID: a
    // position and a rotation in the world. Scripts asking where such an object,
    // or one below it, is get these. An object given once keeps its last place.
    // `points` are, for a head, the points of its fitted face model (Candide's 115, shaped and posed,
    // in the camera's space): what Head.getBarycentricPos and Head.getPosition(index) answer from.
    bool setTracked(const QHash<QString, std::pair<QVector3D, QQuaternion>> &places, QString &error,
                    const QHash<QString, QList<QVector3D>> &points = {});
    // The faces tracking found in a frame, each as its points on the screen with x and y
    // from 0 to 1 (y from the top). Heads answer scripts' getFacesCount and getLandmark from these.
    bool setFaces(const QList<QList<QPointF>> &faces, QString &error);
    // The face mesh network's expression weights, per face, by name ("EyeBlinkLeft" ...).
    bool setFaceExpressions(const QList<QHash<QString, double>> &weights, QString &error);
    // The numbers the models scripts built gave in the last frame, by component UID and output
    // name, and the numbers scripts have given those models' inputs, by component and input name.
    bool setModelOutputs(const QHash<QString, QHash<QString, QList<float>>> &outputs, QString &error);
    QHash<QString, QHash<QString, QList<float>>> modelInputs();
    // Every script's current status, and every write so far in the order made.
    LensScriptResult &result() { return state; }
    // The sounds asked for since the last call, in order.
    QList<LensAudioAction> takeAudio();
    // The hints asked for since the last call, in order.
    QList<LensHint> takeHints();
    // The picture-picker requests since the last call.
    QList<LensPhotoRequest> takePhotos();
    // The user chose a picture for this texture: run the script's changed callback.
    bool imagePicked(const QString &texture, QString &error);

private:
    struct Heap;
    bool collect(bool ok, QString &error);
    Heap *heap;
    LensScriptResult state;
    QList<LensAudioAction> sounds;
    QList<LensHint> hints;
    QList<LensPhotoRequest> photos;
};

// start() alone, for callers that only need the startup writes.
bool runLensScripts(const QJsonArray &records, const std::function<QByteArray(const QString &)> &loadSource,
                    double time, LensScriptResult &result, QString &error);

// Applies pass writes to the passes already resolved in `draws` and marks
// them applied. A write reaches every visual that uses the material, since a
// material's pass is shared. Numeric values only; texture and non-pass writes
// stay unapplied.
void applyScriptWrites(LensScriptResult &result, LensDrawList &draws);

// The last `enabled` value scripts assigned to each component or scene object,
// by UID, for resolveLensDraws. Marks those writes applied.
QHash<QString, bool> scriptEnabledStates(LensScriptResult &result);

// The last mask texture scripts assigned to each camera component, by UID,
// for resolveLensDraws. Marks those writes applied.
QHash<QString, QString> scriptCameraMasks(LensScriptResult &result);

// Where scripts put scene objects (the last value of each part), by object
// UID, for the scene tree. Marks those writes applied.
struct LensTransformWrite {
    bool hasPosition = false, hasRotation = false, hasScale = false;
    QVector3D position, scale{1, 1, 1};
    QQuaternion rotation;
};
QHash<QString, LensTransformWrite> scriptTransforms(LensScriptResult &result);

// Where scripts hold animation clips: by AnimationMixer component UID, then
// by layer name. Marks those writes applied.
struct LensClipState {
    float weight = 1;
    bool playing = false;
    float position = 0; // seconds into the clip
};
QHash<QString, QHash<QString, LensClipState>> scriptClipStates(LensScriptResult &result);

// The weights scripts gave to face stretch features: by FaceStretchVisual
// component UID, then by feature name. Marks those writes applied.
QHash<QString, QHash<QString, double>> scriptStretchWeights(LensScriptResult &result);

// The radius and intensity scripts gave to liquify effects, by LiquifyVisual
// component UID; a value they did not set is NaN. Marks those writes applied.
QHash<QString, std::pair<double, double>> scriptLiquify(LensScriptResult &result);

// The materials scripts gave to visuals (`mainMaterial`) and the textures
// they put into material slots, for resolveLensDraws. Marks those writes applied.
LensSceneWrites scriptSceneWrites(LensScriptResult &result);
