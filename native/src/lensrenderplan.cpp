#include "lensrenderplan.h"

#include "sceneaccess.h"

#include <QHash>
#include <QtEndian>
#include <algorithm>

using namespace scene;

namespace {

bool hasField(const QJsonArray &records, const QString &name)
{
    return !field(records, name).isEmpty();
}

bool isSet(const QString &uid)
{
    return !uid.isEmpty() && uid != QLatin1String("-1:-1");
}

// Newer scenes store a 64-bit mask as little-endian bytes; older ones store an integer.
quint64 layerMask(const QJsonArray &records, const QString &olderName)
{
    const auto bytes = QByteArray::fromHex(field(records, "layerV2").value("hex").toString().toLatin1());
    if (bytes.size() == 8)
        return qFromLittleEndian<quint64>(bytes.constData());
    return quint64(field(records, olderName).value("value").toDouble(0));
}

qint64 integer(const QJsonArray &records, const QString &name, qint64 fallback = 0)
{
    const auto node = field(records, name);
    return node.contains("value") ? qint64(node.value("value").toDouble(double(fallback))) : fallback;
}

std::array<float, 4> color(const QJsonArray &records, const QString &name)
{
    std::array<float, 4> result{0, 0, 0, 0};
    const auto stored = field(records, name).value("value").toArray();
    for (int i = 0; i < 4 && i < stored.size(); ++i)
        result[i] = float(stored[i].toDouble());
    return result;
}

struct Assets {
    QHash<QString, QJsonArray> byUid;
    QString providerType(const QString &uid) const { return value(group(byUid.value(uid), "provider"), "type"); }
};

LensTargetStart fromTexture(const Assets &assets, const QString &uid)
{
    LensTargetStart start;
    const QString type = assets.providerType(uid);
    if (type == "Provider.CameraTextureProvider") {
        start.kind = LensTargetStart::Kind::Camera;
    } else if (type == "Provider.RenderTargetProvider") {
        start.kind = LensTargetStart::Kind::Target;
        start.target = uid;
    } else {
        start.kind = LensTargetStart::Kind::Unsupported;
        start.detail = type.isEmpty() ? QStringLiteral("missing asset %1").arg(uid) : type;
    }
    return start;
}

// `settings` holds either a clear option (0 none, 1 background, 2 color,
// 3 texture, the Lens Studio ClearColorOption numbering) or the older
// enableClearColor flag. `cameraLevel` selects the older camera behavior, where
// an input texture is drawn even though the clear flag is off.
LensTargetStart readStart(const Assets &assets, const QJsonArray &settings, const QString &input,
                          const QString &colorName, bool cameraLevel)
{
    LensTargetStart start;
    const QString optionName = hasField(settings, "clearColorOption") ? "clearColorOption" : "ClearColorOption";
    if (hasField(settings, optionName)) {
        switch (integer(settings, optionName)) {
        case 1: start.kind = LensTargetStart::Kind::Camera; break;
        case 2:
            start.kind = LensTargetStart::Kind::Color;
            start.color = color(settings, colorName);
            break;
        case 3:
            if (isSet(input))
                start = fromTexture(assets, input);
            break;
        default: break;
        }
        return start;
    }
    const bool clear = field(settings, "enableClearColor").value("value").toBool(false);
    if (isSet(input) && (clear || cameraLevel))
        return fromTexture(assets, input);
    if (clear) {
        start.kind = LensTargetStart::Kind::Color;
        start.color = color(settings, colorName);
    }
    return start;
}

// Stands for the screen in a scene that has no renderOutput record.
const QString implicitOutput = QStringLiteral("implicit:screen");

struct Walk {
    const Assets &assets;
    // Where a camera draws when it names no target at all; empty leaves such a
    // camera out (shadow cameras in newer scenes). Older scenes (core version 82
    // and the like) store every camera that way: they draw to the scene's output.
    QString defaultTarget;
    QList<LensCameraStep> cameras;
    QList<LensTargetStart> cameraStarts; // each camera's own setting, parallel to `cameras`
    QList<LensVisual> visuals;
    QList<quint64> visualLayers;
    QList<int> cameraIndex;
    int index = 0;

    void objects(const QJsonArray &list)
    {
        for (const auto &entry : list) {
            const auto object = entry.toObject().value("children").toArray();
            // A disabled object hides its whole subtree.
            if (!field(object, "isuserenabled").value("value").toBool(true))
                continue;
            const quint64 layers = layerMask(object, "layer");
            for (const auto &componentEntry : group(object, "components")) {
                const auto component = componentEntry.toObject().value("children").toArray();
                const int position = index++;
                if (!field(component, "isenabled").value("value").toBool(true))
                    continue;
                const QString type = value(component, "type");
                if (type == "Component.Camera")
                    camera(object, component, position);
                // Image and Text are drawn like the *Visual components but are not named so.
                else if (type.endsWith("Visual") || type == "Component.Image" || type == "Component.Text")
                    visual(object, component, type, layers, position);
            }
            objects(group(object, "children"));
        }
    }

    void camera(const QJsonArray &object, const QJsonArray &component, int position)
    {
        // Newer scenes keep the target, input and clear option in the first color attachment.
        const auto attachments = group(component, "mrtColorRenderTargets");
        const auto attachment = attachments.isEmpty() ? QJsonArray() : attachments[0].toObject().value("children").toArray();
        LensCameraStep step;
        step.target = hasField(component, "rendertarget") ? value(group(component, "rendertarget"), "uid")
                                                          : value(group(attachment, "mrtTargetTexture"), "uid");
        if (!defaultTarget.isEmpty() && !hasField(component, "rendertarget") && attachments.isEmpty())
            step.target = defaultTarget;
        else if (!isSet(step.target) || assets.providerType(step.target) != "Provider.RenderTargetProvider")
            return;
        step.object = value(object, "name");
        step.component = value(component, "uid");
        step.renderOrder = integer(component, hasField(component, "renderOrder") ? "renderOrder" : "renderorder");
        step.secondaryOrder = integer(component, "secondaryRenderOrder");
        step.layers = layerMask(component, "renderLayer");
        // A maskTexture field is what a script assigns; it wins over the stored attachment mask.
        step.mask = hasField(component, "maskTexture") ? value(group(component, "maskTexture"), "uid")
                                                       : value(group(attachment, "mrtMaskTexture"), "uid");
        if (!isSet(step.mask)) {
            step.mask.clear();
        } else {
            const auto provider = group(assets.byUid.value(step.mask), "provider");
            step.maskKind = value(provider, "type") == "Provider.SegmentationTextureProvider" ? value(provider, "selectedMask")
                                                                                              : value(provider, "type");
        }

        const bool older = hasField(component, "inputtexture");
        const QString input = older ? value(group(component, "inputtexture"), "uid")
                                    : value(group(attachment, "mrtInputTexture"), "uid");
        const bool optionOnAttachment = hasField(attachment, "clearColorOption");
        cameraStarts.append(readStart(assets, optionOnAttachment ? attachment : component, input,
                                      hasField(attachment, "mrtClearColor") ? "mrtClearColor" : "clearColor", true));
        if (cameraStarts.last().kind == LensTargetStart::Kind::Color && !optionOnAttachment &&
            hasField(attachment, "mrtClearColor"))
            cameraStarts.last().color = color(attachment, "mrtClearColor");
        if (attachments.size() > 1) {
            const auto more = attachments[1].toObject().value("children").toArray();
            const QString uid = value(group(more, "mrtTargetTexture"), "uid");
            if (isSet(uid) && uid != step.target && assets.providerType(uid) == "Provider.RenderTargetProvider") {
                step.second = uid;
                step.secondClears = integer(more, "clearColorOption") == 2;
                step.secondColor = color(more, "mrtClearColor");
            }
        }
        cameras.append(step);
        cameraIndex.append(position);
    }

    void visual(const QJsonArray &object, const QJsonArray &component, const QString &type, quint64 layers, int position)
    {
        LensVisual item;
        item.component = value(component, "uid");
        item.type = type;
        item.object = value(object, "name");
        item.renderOrder = int(integer(component, "renderorder"));
        item.sceneIndex = position;
        visuals.append(item);
        visualLayers.append(layers);
    }
};

} // namespace

bool buildRenderPlan(const QJsonArray &records, LensRenderPlan &plan, QString &error)
{
    plan = {};
    Assets assets;
    for (const auto &entry : group(records, "assets")) {
        const auto asset = entry.toObject().value("children").toArray();
        const QString uid = value(asset, "uid");
        if (!uid.isEmpty())
            assets.byUid.insert(uid, asset);
    }
    const bool implicitScreen = field(records, "renderOutput").isEmpty();
    plan.output = implicitScreen ? implicitOutput : value(group(records, "renderOutput"), "uid");
    if (!implicitScreen && assets.providerType(plan.output) != "Provider.RenderTargetProvider") {
        error = QStringLiteral("The scene's render output is not a render target.");
        return false;
    }

    Walk walk{assets, {}, {}, {}, {}, {}, {}, 0};
    walk.objects(group(records, "sceneobjects"));
    // No camera names a target: the older layout, where cameras draw to the output.
    if (walk.cameras.isEmpty()) {
        walk.defaultTarget = plan.output;
        walk.visuals.clear();
        walk.visualLayers.clear();
        walk.index = 0;
        walk.objects(group(records, "sceneobjects"));
    }

    // Order the cameras, keeping each one's own start setting alongside it.
    QList<int> order(walk.cameras.size());
    for (int i = 0; i < order.size(); ++i)
        order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const auto &x = walk.cameras[a], &y = walk.cameras[b];
        if (x.renderOrder != y.renderOrder)
            return x.renderOrder < y.renderOrder;
        if (x.secondaryOrder != y.secondaryOrder)
            return x.secondaryOrder < y.secondaryOrder;
        return walk.cameraIndex[a] < walk.cameraIndex[b];
    });

    QList<bool> seen(walk.visuals.size(), false);
    plan.targets.append(plan.output);
    if (!implicitScreen) {
        const QString preview = value(group(records, "previewOutput"), "uid");
        if (preview != plan.output && assets.providerType(preview) == "Provider.RenderTargetProvider")
            plan.preview = preview;
    }
    for (int source : std::as_const(order)) {
        LensCameraStep step = walk.cameras[source];
        step.startsTarget = std::none_of(plan.cameras.cbegin(), plan.cameras.cend(),
                                         [&](const LensCameraStep &earlier) { return earlier.target == step.target; });
        if (step.startsTarget) {
            const auto provider = group(assets.byUid.value(step.target), "provider");
            step.start = readStart(assets, provider, value(group(provider, "inputtexture"), "uid"), "clearColor", false);
            if (step.start.kind == LensTargetStart::Kind::Keep)
                step.start = walk.cameraStarts[source];
            // The implicit screen starts each frame as the camera picture.
            if (step.target == implicitOutput && step.start.kind == LensTargetStart::Kind::Keep)
                step.start.kind = LensTargetStart::Kind::Camera;
            // A target that names itself as its input keeps what it has.
            if (step.start.kind == LensTargetStart::Kind::Target && step.start.target == step.target)
                step.start = {};
        }
        for (const QString &uid : {step.target, step.start.target, step.second})
            if (!uid.isEmpty() && !plan.targets.contains(uid))
                plan.targets.append(uid);
        for (int i = 0; i < walk.visuals.size(); ++i) {
            if (walk.visualLayers[i] & step.layers) {
                step.visuals.append(walk.visuals[i]);
                seen[i] = true;
            }
        }
        std::stable_sort(step.visuals.begin(), step.visuals.end(), [](const LensVisual &a, const LensVisual &b) {
            return a.renderOrder != b.renderOrder ? a.renderOrder < b.renderOrder : a.sceneIndex < b.sceneIndex;
        });
        plan.cameras.append(step);
    }
    for (int i = 0; i < walk.visuals.size(); ++i)
        if (!seen[i])
            plan.unseen.append(walk.visuals[i]);
    // A render target's own size. The scene stores a resolution for every target, also for one
    // that follows the screen (the editor's preview size then, 900 by 1600 mostly). The
    // provider's `outputResolution` is read as the switch: 1 for a target that keeps its stored
    // size, 0 or absent for one the size of the screen. Checked on one Lens only, and only the
    // 0 side: 58235580878's bloom target (280 by 540, outputResolution 0) is 3.28 from the
    // original at the frame's size and 5.51 at its stored size. A provider made by a script
    // says so itself (useScreenResolution false). The output is always the frame's size.
    for (const QString &uid : std::as_const(plan.targets)) {
        if (uid == plan.output || uid == plan.preview) // both are the frame's size
            continue;
        const auto provider = group(walk.assets.byUid.value(uid), "provider");
        const auto stored = field(provider, "resolution").value("value").toArray();
        const QSize size(int(stored.at(0).toDouble()), int(stored.at(1).toDouble()));
        const bool ownSize = hasField(provider, "useScreenResolution") ? !field(provider, "useScreenResolution").value("value").toBool(true)
                                                                       : integer(provider, "outputResolution") == 1;
        if (ownSize && size.width() > 0 && size.height() > 0)
            plan.targetSizes.insert(uid, size);
    }
    return true;
}

QRectF screenTransformRect(const QRectF &parent, double left, double right, double bottom, double top)
{
    const QPointF center = parent.center();
    const double halfWidth = parent.width() / 2, halfHeight = parent.height() / 2;
    return QRectF(QPointF(center.x() + left * halfWidth, center.y() + bottom * halfHeight),
                  QPointF(center.x() + right * halfWidth, center.y() + top * halfHeight));
}
