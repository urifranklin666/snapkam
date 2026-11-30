#include "lensrig.h"

#include "sceneaccess.h"

#include <QJsonObject>
#include <QtEndian>
#include <algorithm>
#include <cmath>

using namespace scene;

namespace {
// The pair of keys around `time` and how far between them it lies.
struct Span {
    qsizetype first = 0, second = 0;
    float part = 0;
};

Span spanAt(const QList<float> &times, float time)
{
    if (times.isEmpty() || time <= times.first())
        return {};
    if (time >= times.last())
        return {times.size() - 1, times.size() - 1, 0};
    const qsizetype second = std::upper_bound(times.cbegin(), times.cend(), time) - times.cbegin();
    const float length = times[second] - times[second - 1];
    return {second - 1, second, length > 0 ? (time - times[second - 1]) / length : 0};
}

QList<float> numbers(const QJsonArray &object, const char *name, int count, float fill)
{
    const QJsonArray array = field(object, name).value("value").toArray();
    QList<float> out;
    for (int i = 0; i < count; ++i)
        out.append(float(array.at(i).toDouble(i == 3 ? 1 : fill)));
    return out;
}
} // namespace

QVector3D LensRigTrack::vectorAt(float time) const
{
    if (vectors.isEmpty())
        return {};
    const Span span = spanAt(times, time);
    return vectors[span.first] * (1 - span.part) + vectors[span.second] * span.part;
}

QQuaternion LensRigTrack::rotationAt(float time) const
{
    if (rotations.isEmpty())
        return {};
    const Span span = spanAt(times, time);
    return QQuaternion::slerp(rotations[span.first], rotations[span.second], span.part);
}

QList<QMatrix4x4> LensRig::matrices(double time, bool play) const
{
    QList<QMatrix4x4> out(nodes.size());
    QList<int> governing(nodes.size(), -1); // the mixer at or above each node
    for (qsizetype i = 0; i < nodes.size(); ++i) {
        const LensRigNode &node = nodes[i];
        governing[i] = node.mixer >= 0 ? node.mixer : node.parent >= 0 ? governing[node.parent] : -1;
        QVector3D position = node.position, scale = node.scale;
        QQuaternion rotation = node.rotation;
        if (play && !node.layers.isEmpty() && governing[i] >= 0) {
            // The first clip with any weight that names one of this node's layers plays:
            // one a script drives, or, in a mixer that plays by itself, one the scene has switched on.
            // A driven clip that is playing goes before one that stands still.
            const bool autoplay = mixers[governing[i]].autoplay;
            const QList<LensRigClip> &clips = mixers[governing[i]].clips;
            QList<const LensRigClip *> ordered;
            for (const LensRigClip &clip : clips)
                if (clip.controlled && clip.playing)
                    ordered.append(&clip);
            for (const LensRigClip &clip : clips)
                if (!(clip.controlled && clip.playing))
                    ordered.append(&clip);
            for (const LensRigClip *candidate : std::as_const(ordered)) {
                const LensRigClip &clip = *candidate;
                if (clip.weight <= 0 || (!clip.controlled && (!autoplay || clip.disabled)))
                    continue;
                const auto layer = std::find_if(node.layers.cbegin(), node.layers.cend(),
                                                [&](const LensRigNode::Layer &entry) { return entry.name == clip.layer; });
                if (layer == node.layers.cend())
                    continue;
                const float length = clip.to - clip.from;
                float at = length > 0 ? float(std::fmod(time * clip.speed, double(length))) : 0;
                if (at < 0)
                    at += length;
                if (clip.controlled)
                    at = std::clamp(clip.position, 0.0f, std::max(0.0f, length));
                at = clip.reversed ? clip.to - at : clip.from + at;
                if (layer->position >= 0)
                    position = tracks[layer->position].vectorAt(at);
                if (layer->rotation >= 0)
                    rotation = tracks[layer->rotation].rotationAt(at);
                if (layer->scale >= 0)
                    scale = tracks[layer->scale].vectorAt(at);
                break;
            }
        }
        QMatrix4x4 local;
        if (!node.head) {
            local.translate(position);
            local.rotate(rotation);
            local.scale(scale);
        }
        out[i] = node.head || node.parent < 0 ? local : out[node.parent] * local;
    }
    return out;
}

bool LensRig::animated() const
{
    QList<int> governing(nodes.size(), -1);
    for (qsizetype i = 0; i < nodes.size(); ++i) {
        const LensRigNode &node = nodes[i];
        governing[i] = node.mixer >= 0 ? node.mixer : node.parent >= 0 ? governing[node.parent] : -1;
        if (node.layers.isEmpty() || governing[i] < 0)
            continue;
        const bool autoplay = mixers[governing[i]].autoplay;
        for (const LensRigClip &clip : mixers[governing[i]].clips)
            for (const auto &layer : node.layers)
                if (clip.weight > 0 && clip.layer == layer.name && clip.to > clip.from &&
                    (clip.controlled || (autoplay && !clip.disabled)))
                    return true;
    }
    return false;
}

bool readLensRig(const QJsonArray &records, const QByteArray &tail, LensRig &rig, QString &error)
{
    rig = {};
    QHash<QString, QJsonArray> assets;
    for (const auto &entry : group(records, "assets")) {
        const QJsonArray asset = entry.toObject().value("children").toArray();
        assets.insert(value(asset, "uid"), asset);
    }
    QHash<QString, int> trackIndex;
    // A track by its asset UID: index into rig.tracks, or -1 when it is absent or of another kind.
    const auto track = [&](const QString &uid, bool rotation) {
        if (uid.isEmpty() || uid == "-1:-1" || !assets.contains(uid))
            return -1;
        if (trackIndex.contains(uid))
            return trackIndex.value(uid);
        const QJsonArray asset = assets.value(uid);
        const QString type = value(asset, "type");
        const bool keyed = rotation ? type.startsWith("Asset.QuaternionAnimationTrack") && type.endsWith("KeyFramed")
                                    : type.startsWith("Asset.Vec3AnimationTrack") && type.endsWith("KeyFramed");
        const QJsonObject keys = field(asset, "keys");
        const qint64 count = keys.value("count").toInteger(-1), start = keys.value("tailOffset").toInteger(-1);
        const int size = rotation ? 20 : 16; // seconds, then x y z (w)
        int index = -1;
        if (keyed && count > 0 && count <= 100000 && start >= 0 && start + count * size <= tail.size()) {
            LensRigTrack read;
            bool good = true;
            for (qint64 i = 0; i < count && good; ++i) {
                const char *key = tail.constData() + start + i * size;
                const auto number = [&](int at) { return qFromLittleEndian<float>(key + at * 4); };
                good = std::isfinite(number(0)) && (read.times.isEmpty() || number(0) >= read.times.last());
                read.times.append(number(0));
                if (rotation) {
                    const QQuaternion turn(number(4), number(1), number(2), number(3));
                    good = good && turn.lengthSquared() > 0.25f && turn.lengthSquared() < 4;
                    read.rotations.append(turn.normalized());
                } else {
                    read.vectors.append(QVector3D(number(1), number(2), number(3)));
                    good = good && std::isfinite(read.vectors.last().lengthSquared());
                }
            }
            if (good) {
                index = int(rig.tracks.size());
                rig.tracks.append(read);
            }
        }
        trackIndex.insert(uid, index);
        return index;
    };
    struct Pending {
        QJsonArray objects;
        int parent;
    };
    QList<Pending> queue{{group(records, "sceneobjects"), -1}};
    // Bones are named by scene object UID, which may come later in the walk.
    QList<std::pair<QString, QList<std::pair<QString, QString>>>> skinsByUid;
    while (!queue.isEmpty()) {
        const Pending level = queue.takeFirst();
        for (const auto &entry : level.objects) {
            const QJsonArray object = entry.toObject().value("children").toArray();
            if (rig.nodes.size() >= 100000) {
                error = QStringLiteral("The scene has too many objects.");
                rig = {};
                return false;
            }
            LensRigNode node;
            node.uid = value(object, "uid");
            node.name = value(object, "name");
            node.parent = level.parent;
            const auto p = numbers(object, "position", 3, 0), r = numbers(object, "rotation", 4, 0), s = numbers(object, "scale", 3, 1);
            node.position = QVector3D(p[0], p[1], p[2]);
            node.rotation = QQuaternion(r[3], r[0], r[1], r[2]);
            node.scale = QVector3D(s[0], s[1], s[2]);
            for (const auto &componentEntry : group(object, "components")) {
                const QJsonArray component = componentEntry.toObject().value("children").toArray();
                if (!field(component, "isenabled").value("value").toBool(true))
                    continue;
                const QString type = value(component, "type");
                if (type == "Component.Head") {
                    node.head = true;
                } else if (type == "Component.AnimationMixer") {
                    LensRigMixer mixer;
                    mixer.uid = value(component, "uid");
                    mixer.autoplay = field(component, "autoplay").value("value").toBool(false);
                    for (const auto &clipEntry : group(component, "clips")) {
                        const QJsonArray stored = clipEntry.toObject().value("children").toArray();
                        LensRigClip clip;
                        clip.layer = value(stored, "layer");
                        clip.from = float(field(stored, "from").value("value").toDouble(0));
                        clip.to = float(field(stored, "to").value("value").toDouble(0));
                        clip.speed = float(field(stored, "speedRatio").value("value").toDouble(1));
                        clip.weight = float(field(stored, "weight").value("value").toDouble(1));
                        clip.reversed = field(stored, "reversed").value("value").toBool(false);
                        // A mixer lists every clip its model came with; the Lens switches most off.
                        clip.disabled = field(stored, "disabled").value("value").toBool(false);
                        mixer.clips.append(clip);
                    }
                    node.mixer = int(rig.mixers.size());
                    rig.mixers.append(mixer);
                } else if (type == "Component.Animation") {
                    for (const auto &layerEntry : group(component, "animationLayers")) {
                        const QJsonArray stored = layerEntry.toObject().value("children").toArray();
                        const QJsonArray layer = assets.value(value(group(stored, "layer"), "uid"));
                        LensRigNode::Layer read;
                        read.name = value(stored, "layername");
                        read.position = track(value(group(layer, "pos"), "uid"), false);
                        read.rotation = track(value(group(layer, "rot"), "uid"), true);
                        read.scale = track(value(group(layer, "scl"), "uid"), false);
                        node.layers.append(read);
                    }
                } else if (type == "Component.Skin") {
                    QList<std::pair<QString, QString>> bones;
                    for (const auto &boneEntry : group(component, "skinbones")) {
                        const QJsonArray bone = boneEntry.toObject().value("children").toArray();
                        bones.append({value(bone, "name"), value(group(bone, "bone"), "uid")});
                    }
                    skinsByUid.append({value(component, "uid"), bones});
                }
            }
            const int index = int(rig.nodes.size());
            rig.byUid.insert(node.uid, index);
            rig.nodes.append(node);
            // Children go to the back of the queue: breadth first keeps parents before children.
            queue.append({group(object, "children"), index});
        }
    }
    for (const auto &skin : std::as_const(skinsByUid)) {
        QHash<QString, int> bones;
        for (const auto &bone : skin.second)
            if (rig.byUid.contains(bone.second))
                bones.insert(bone.first, rig.byUid.value(bone.second));
        rig.skins.insert(skin.first, bones);
    }
    return true;
}
