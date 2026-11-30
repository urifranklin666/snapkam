#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QMatrix4x4>
#include <QQuaternion>
#include <QString>
#include <QVector3D>

// A Lens's scene objects as a tree of transforms that can be played: where
// every object is at a given time, for placing 3D meshes and for skinning.
//
// An object's place is its stored position, rotation and scale, unless it has
// an Animation component whose layer a playing clip names: then the layer's
// key-framed tracks replace them. Clips come from the nearest AnimationMixer
// at or above the object; only a mixer set to play by itself is played.

// Keys of one track, in seconds. Either `vectors` or `rotations` is filled.
struct LensRigTrack {
    QList<float> times;
    QList<QVector3D> vectors;
    QList<QQuaternion> rotations;
    QVector3D vectorAt(float time) const;
    QQuaternion rotationAt(float time) const;
};

struct LensRigClip {
    QString layer;
    float from = 0, to = 0; // seconds
    float speed = 1, weight = 1;
    bool reversed = false;
    // Switched off in the scene: not played by itself. A script can still start it.
    bool disabled = false;
    // Set when a script drives the clip: then `position` (seconds into the clip)
    // is where it stands, whatever the time, and `weight` is the script's.
    bool controlled = false;
    bool playing = true; // of a driven clip: false when the script stopped or paused it, or it ran out
    float position = 0;
};

struct LensRigMixer {
    QString uid; // of the AnimationMixer component
    bool autoplay = false;
    QList<LensRigClip> clips;
};

struct LensRigNode {
    QString uid, name;
    int parent = -1;
    QVector3D position, scale{1, 1, 1};
    QQuaternion rotation;
    // A Head component: the tracked head stands in for this object's own
    // transform, so matrices below it are in the head's space.
    bool head = false;
    int mixer = -1; // index into LensRig::mixers when this object has one
    struct Layer {
        QString name;
        int position = -1, rotation = -1, scale = -1; // indices into LensRig::tracks
    };
    QList<Layer> layers;
};

struct LensRig {
    QList<LensRigNode> nodes; // parents before children
    QList<LensRigTrack> tracks;
    QList<LensRigMixer> mixers;
    QHash<QString, int> byUid;
    // By Skin component UID: the scene object (node index) each named bone is.
    QHash<QString, QHash<QString, int>> skins;
    // Every node's matrix at `time`: in the space of the nearest Head above it,
    // or in the world when there is none. A Head node itself is the identity.
    // With `play` false every object stays in its stored rest pose.
    QList<QMatrix4x4> matrices(double time, bool play = true) const;
    // True when some node is moved by a playing clip.
    bool animated() const;
};

// Reads the tree from decoded scene records. `tail` is the scene file after
// its records, where tracks keep their keys.
bool readLensRig(const QJsonArray &records, const QByteArray &tail, LensRig &rig, QString &error);
