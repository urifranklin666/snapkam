#include "lensanimation.h"
#include "lensrenderplan.h"

#include <QJsonObject>
#include <cstdio>

static int failures = 0;

static void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAIL %s\n", what);
    }
}

// Builders for the record shape decodeSceneRecords produces.
static QJsonObject val(const char *name, const QJsonValue &value) { return {{"name", name}, {"value", value}}; }
static QJsonObject hex(const char *name, const char *bytes) { return {{"name", name}, {"hex", bytes}}; }
static QJsonObject grp(const char *name, const QJsonArray &children) { return {{"name", name}, {"children", children}}; }
static QJsonObject item(const QJsonArray &children) { return {{"children", children}}; }
static QJsonObject ref(const char *name, const char *uid) { return grp(name, {val("uid", uid)}); }

static QJsonObject asset(const char *uid, const char *providerType, QJsonArray provider = {})
{
    provider.prepend(val("type", providerType));
    return item({val("uid", uid), grp("provider", provider)});
}

static QJsonObject visual(const char *uid, const char *type, int order, bool enabled = true)
{
    return item({val("uid", uid), val("type", type), val("isenabled", enabled), val("renderorder", order)});
}

static QJsonObject records(const QJsonArray &assets, const QJsonArray &objects, const char *output = "1:1")
{
    return {{"records", QJsonArray{ref("renderOutput", output), grp("assets", assets), grp("sceneobjects", objects)}}};
}

static QStringList names(const LensCameraStep &step)
{
    QStringList result;
    for (const auto &visual : step.visuals)
        result.append(visual.component);
    return result;
}

// Older layout, shaped like Lens 45603190879: a face camera draws into its own
// target, and the output target starts from that target.
static void olderLayoutChain()
{
    const auto object = [](const char *name, int layer, QJsonArray components, QJsonArray children = {},
                           bool enabled = true) {
        return item({val("name", name), val("layer", layer), val("isuserenabled", enabled),
                     grp("components", components), grp("children", children)});
    };
    const auto camera = [](int order, int layer, const char *target) {
        return item({val("uid", "camera"), val("type", "Component.Camera"), val("isenabled", true),
                     val("renderorder", order), val("renderLayer", layer), ref("inputtexture", "2:2"),
                     ref("rendertarget", target), val("enableClearColor", false), val("clearColor", QJsonArray{0, 0, 0, 0})});
    };
    const QJsonArray assets{
        asset("2:2", "Provider.CameraTextureProvider"),
        asset("1:1", "Provider.RenderTargetProvider", {ref("inputtexture", "9:9"), val("enableClearColor", true)}),
        asset("9:9", "Provider.RenderTargetProvider", {ref("inputtexture", "-1:-1"), val("enableClearColor", false)}),
    };
    const QJsonArray objects{
        // Listed first but drawn second.
        object("3D", 1, {camera(1, 16, "1:1")},
               {object("Vignette", 16, {visual("vignette", "Component.PostEffectVisual", 25)}),
                object("Lookup", 16, {visual("lookup", "Component.PostEffectVisual", 0)})}),
        object("FE", 1, {camera(0, 2, "9:9")},
               {object("Retouch", 2, {visual("retouch", "Component.RetouchVisual", 2)}),
                object("Smoothing", 2, {visual("smoothing", "Component.PostEffectVisual", 0)}),
                object("Image", 2, {visual("image", "Component.Image", 3)}),
                object("Both", 18, {visual("both", "Component.SpriteVisual", 5)}),
                object("Hidden", 2, {visual("hidden", "Component.SpriteVisual", 1)}, {}, false),
                object("Off", 2, {visual("off", "Component.SpriteVisual", 1, false)}),
                object("Orphan", 1, {visual("orphan", "Component.SpriteVisual", 1)}),
                object("Script", 2, {item({val("uid", "script"), val("type", "Component.ScriptComponent")})})}),
    };
    LensRenderPlan plan;
    QString error;
    check(buildRenderPlan(records(assets, objects).value("records").toArray(), plan, error), "older layout builds");
    check(plan.output == "1:1" && plan.targets == QStringList({"1:1", "9:9"}), "older layout targets");
    check(plan.cameras.size() == 2, "older layout has two cameras");
    if (plan.cameras.size() != 2)
        return;
    const auto &face = plan.cameras[0], &main = plan.cameras[1];
    check(face.object == "FE" && face.target == "9:9" && main.object == "3D" && main.target == "1:1",
          "cameras follow render order, not scene order");
    check(names(face) == QStringList({"smoothing", "retouch", "image", "both"}),
          "face camera visuals by render order, including an Image component");
    check(names(main) == QStringList({"lookup", "both", "vignette"}), "main camera visuals by render order");
    check(face.startsTarget && face.start.kind == LensTargetStart::Kind::Camera,
          "a target without a setting starts from the camera's input texture");
    check(main.startsTarget && main.start.kind == LensTargetStart::Kind::Target && main.start.target == "9:9",
          "the target's own input wins over the camera's input texture");
    check(plan.unseen.size() == 1 && plan.unseen[0].component == "orphan", "visual on no camera layer is unseen");
}

// Newer layout: 64-bit layer masks and settings in the first color attachment.
static void newerLayout()
{
    const auto object = [](const char *name, const char *layer, QJsonArray components) {
        return item({val("name", name), hex("layerV2", layer), val("isuserenabled", true), grp("components", components)});
    };
    const auto camera = [](double order, int secondary, const char *layer, const char *target, int option,
                           const char *input = "-1:-1") {
        return item({val("uid", "camera"), val("type", "Component.Camera"), val("isenabled", true),
                     val("renderOrder", order), val("secondaryRenderOrder", secondary), hex("layerV2", layer),
                     grp("mrtColorRenderTargets",
                         {item({ref("mrtTargetTexture", target), ref("mrtInputTexture", input),
                                val("clearColorOption", option), val("mrtClearColor", QJsonArray{0.5, 0.25, 0, 1})})})});
    };
    const auto target = [](const char *uid, int option, const char *input = "-1:-1") {
        return asset(uid, "Provider.RenderTargetProvider",
                     {ref("inputtexture", input), val("clearColorOption", option), val("clearColor", QJsonArray{1, 0, 0, 1})});
    };
    const char *const low = "0100000000000000", *const high = "0000000001000000", *const all = "ffffffffffffffff";
    const QJsonArray assets{
        target("1:1", 1), target("3:3", 0), target("4:4", 2), target("5:5", 3, "7:7"), target("6:6", 3, "6:6"),
        asset("7:7", "Provider.FileTextureProvider"),
        asset("8:8", "Provider.SegmentationTextureProvider", {val("selectedMask", "body")}),
    };
    const QJsonArray objects{
        object("Second", low, {camera(0, 0, low, "1:1", 0), visual("sprite", "Component.SpriteVisual", 3)}),
        object("First", low, {camera(0, 0, low, "1:1", 0), visual("mask", "Component.FaceMaskVisual", 3)}),
        object("Shadow", all, {camera(2147483648.0, 0, all, "-1:-1", 0)}),
        object("High", high, {camera(5, 1, high, "3:3", 1), visual("far", "Component.PostEffectVisual", 0)}),
        object("Before", low, {camera(5, 0, high, "4:4", 0)}),
        object("File", low, {camera(6, 0, high, "5:5", 0)}),
        object("Self", low, {camera(7, 0, high, "6:6", 0)}),
        object("Tinted", low, {camera(8, 0, high, "3:3", 2)}),
        object("Masked", low,
               {item({val("uid", "camera"), val("type", "Component.Camera"), val("isenabled", true), val("renderOrder", 9),
                      hex("layerV2", high),
                      grp("mrtColorRenderTargets", {item({ref("mrtTargetTexture", "3:3"), ref("mrtMaskTexture", "8:8")})})})}),
        object("Scripted", low,
               {item({val("uid", "camera"), val("type", "Component.Camera"), val("isenabled", true), val("renderOrder", 10),
                      hex("layerV2", high), ref("maskTexture", "7:7"),
                      grp("mrtColorRenderTargets", {item({ref("mrtTargetTexture", "3:3"), ref("mrtMaskTexture", "8:8")})})})}),
    };
    LensRenderPlan plan;
    QString error;
    check(buildRenderPlan(records(assets, objects).value("records").toArray(), plan, error), "newer layout builds");
    QStringList order;
    for (const auto &step : plan.cameras)
        order.append(step.object);
    check(order == QStringList({"Second", "First", "Before", "High", "File", "Self", "Tinted", "Masked", "Scripted"}),
          "ties use scene order, secondary order breaks equal orders, and a camera without a target is left out");
    if (plan.cameras.size() != 9)
        return;
    check(plan.cameras[6].mask.isEmpty() && plan.cameras[7].mask == "8:8" && plan.cameras[7].maskKind == "body",
          "a camera's attachment mask is read, with the segmentation kind");
    check(plan.cameras[8].mask == "7:7" && plan.cameras[8].maskKind == "Provider.FileTextureProvider",
          "a maskTexture field, as a script assigns it, wins over the attachment mask");
    check(plan.cameras[0].startsTarget && plan.cameras[0].start.kind == LensTargetStart::Kind::Camera,
          "option 1 starts from the camera frame");
    check(!plan.cameras[1].startsTarget && plan.cameras[1].start.kind == LensTargetStart::Kind::Keep,
          "a later camera on the same target does not restart it");
    check(names(plan.cameras[0]) == QStringList({"sprite", "mask"}) && names(plan.cameras[3]) == QStringList({"far"}),
          "64-bit layer masks select visuals, with scene order for equal render orders");
    check(plan.cameras[2].start.kind == LensTargetStart::Kind::Color && plan.cameras[2].start.color[0] == 1.0f,
          "option 2 starts from the target's color");
    check(plan.cameras[3].start.kind == LensTargetStart::Kind::Camera, "a target with option 0 uses the camera's option");
    check(plan.cameras[4].start.kind == LensTargetStart::Kind::Unsupported &&
              plan.cameras[4].start.detail == "Provider.FileTextureProvider",
          "an input texture this engine cannot supply is reported");
    check(plan.cameras[5].start.kind == LensTargetStart::Kind::Keep, "a target that is its own input keeps its contents");
    check(!plan.cameras[6].startsTarget, "a second camera's own clear option is not applied");
    check(plan.unseen.isEmpty(), "every visual is seen");
}

static void missingOutput()
{
    LensRenderPlan plan;
    QString error;
    check(!buildRenderPlan(records({}, {}).value("records").toArray(), plan, error) && !error.isEmpty(),
          "a scene without a render output target is rejected");
}

// Frame choice for animated textures, with the two-key track found in the archives.
static void animatedFrames()
{
    const std::vector<StepKey> keys{{0, 0}, {1.0, 5}}; // five frames over one second
    check(animatedSequenceIndex(keys, 5, 0, false, false) == 0, "an animation starts on its first frame");
    check(animatedSequenceIndex(keys, 5, 0.19, false, false) == 0 && animatedSequenceIndex(keys, 5, 0.21, false, false) == 1,
          "a frame lasts duration / frame count");
    check(animatedSequenceIndex(keys, 5, 0.99, false, false) == 4 && animatedSequenceIndex(keys, 5, 1.01, false, false) == 0,
          "an animation loops after its last frame");
    check(animatedSequenceIndex(keys, 5, 0.01, true, false) == 4 && animatedSequenceIndex(keys, 5, 0.99, true, false) == 0,
          "reversed playback starts on the last frame");
    check(animatedSequenceIndex(keys, 5, 1.01, false, true) == 4 && animatedSequenceIndex(keys, 5, 1.99, false, true) == 0 &&
              animatedSequenceIndex(keys, 5, 2.01, false, true) == 0,
          "ping-pong playback runs back after the last frame");
    check(animatedSequenceIndex({}, 5, 3.0, false, false) == 0 && animatedSequenceIndex({{0, 0}, {0, 5}}, 5, 3.0, false, false) == 0 &&
              animatedSequenceIndex(keys, 0, 3.0, false, false) == 0,
          "a track without usable keys stays on the first frame");
    const std::vector<StepKey> uneven{{0, 0}, {1.0, 1}, {1.5, 3}};
    check(animatedSequenceIndex(uneven, 3, 0.5, false, false) == 0 && animatedSequenceIndex(uneven, 3, 1.3, false, false) == 2,
          "keys with uneven spacing are followed");
}

static void screenRectangles()
{
    const QRectF screen(QPointF(-1, -1), QPointF(1, 1));
    check(screenTransformRect(screen, -1, 1, -1, 1) == screen, "full anchors cover the parent");
    const QRectF corner = screenTransformRect(screen, 0, 1, 0.5, 1); // right half, top quarter
    check(corner.left() == 0 && corner.right() == 1 && corner.top() == 0.5 && corner.bottom() == 1,
          "anchors run from -1 to 1 across the parent, y up");
    const QRectF nested = screenTransformRect(corner, -1, 0, -1, 1);
    check(nested.left() == 0 && nested.right() == 0.5 && nested.top() == 0.5 && nested.bottom() == 1,
          "a child's anchors are relative to its parent's rectangle");
}

int main()
{
    screenRectangles();
    animatedFrames();
    olderLayoutChain();
    newerLayout();
    missingOutput();
    if (failures)
        return 1;
    puts("render plan tests passed");
    return 0;
}
