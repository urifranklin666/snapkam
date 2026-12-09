#include "lensmaterial.h"
#include "lensscript.h"

#include <cmath>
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
static QJsonObject grp(const char *name, const QJsonArray &children) { return {{"name", name}, {"children", children}}; }
static QJsonObject item(const QJsonArray &children) { return {{"children", children}}; }
static QJsonObject ref(const char *name, const char *uid) { return grp(name, {val("uid", uid)}); }

static QJsonObject scriptAsset(const char *uid, const char *path)
{
    return item({val("uid", uid), val("type", "Asset.ScriptAsset"), val("name", path),
                 grp("provider", {val("type", "Provider.FileScriptProvider"), grp("fileinfo", {val("path", path)})})});
}

static QJsonObject input(const char *name, const char *type, const char *uid)
{
    return item({val("name", name), val("typename", type), ref("scriptObject", uid)});
}

static QJsonObject scriptComponent(const char *uid, const char *source, const QJsonArray &values, const QJsonArray &inputs,
                                   bool enabled = true)
{
    return item({val("uid", uid), val("type", "Component.ScriptComponent"), val("isenabled", enabled),
                 grp("valuesManager", {grp("values", values)}), grp("includes", {item({ref("script", source)})}),
                 grp("scriptObjects", inputs), grp("events", {})});
}

static QJsonObject object(const char *uid, const char *name, const QJsonArray &components, const QJsonArray &children = {})
{
    return item({val("uid", uid), val("name", name), val("isuserenabled", true), grp("components", components),
                 grp("children", children)});
}

static QJsonArray scene(const QJsonArray &scriptObjects)
{
    const QJsonArray assets{
        item({val("uid", "m:1"), val("type", "Asset.Material"), val("name", "Sprite"),
              grp("passes", {item({grp("properties", {item({val("name", "baseColor"), val("type", "vec4"),
                                                            val("value", QJsonArray{1, 1, 1, 0.25})}),
                                                      item({val("name", "baseTex"), val("type", "texture"),
                                                            ref("value", "t:1")})})})})}),
        item({val("uid", "t:1"), val("type", "Asset.Texture"), val("name", "Mask")}),
        item({val("uid", "p:1"), val("type", "Asset.ObjectPrefab"), val("name", "Prefab")}),
        item({val("uid", "rm:1"), val("type", "Asset.RenderMesh"), val("name", "Face Mesh")}),
        item({val("uid", "m:2"), val("type", "Asset.Material"), val("name", "Other"),
              grp("passes", {item({grp("properties", {item({val("name", "baseTex"), val("type", "texture"), ref("value", "t:1")})})})})}),
        item({val("uid", "a:snd"), val("type", "Asset.AudioTrackAsset"), val("name", "Sound"),
              grp("provider", {val("type", "Provider.FileAudioTrackProvider"), val("filename", "//Resources/sound.mp3")})}),
        item({val("uid", "t:2"), val("type", "Asset.Texture"), val("name", "Picture"),
              grp("provider", {val("type", "Provider.FileTextureProvider"), grp("fileinfo", {val("path", "Files/picture.png")})})}),
        scriptAsset("s:swap", "Files/swap.js"), scriptAsset("s:move", "Files/move.js"), scriptAsset("s:make", "Files/make.js"), scriptAsset("s:madehead", "Files/madehead.js"), scriptAsset("s:lipsfix", "Files/lipsfix.js"), scriptAsset("s:layers", "Files/layers.js"), scriptAsset("s:ontap", "Files/ontap.js"), scriptAsset("s:anim", "Files/anim.js"), scriptAsset("s:faces", "Files/faces.js"), scriptAsset("s:lips", "Files/lips.js"), scriptAsset("s:look", "Files/look.js"), scriptAsset("s:shares", "Files/shares.js"), scriptAsset("s:asks", "Files/asks.js"),
        scriptAsset("s:tracer", "Files/tracer.js"), scriptAsset("s:pins", "Files/pins.js"), scriptAsset("s:bad", "Files/bad.js"),
        scriptAsset("s:events", "Files/events.js"), scriptAsset("s:api", "Files/api.js"),
        scriptAsset("s:wrapped", "Files/wrapped.ls"), scriptAsset("s:throws", "Files/throws.js"),
        scriptAsset("s:camera", "Files/camera.js"), scriptAsset("s:st", "Files/st.js"),
        scriptAsset("s:old", "Files/old.js"), scriptAsset("s:oldmixer", "Files/oldmixer.js"),
        scriptAsset("s:older", "Files/older.js"), scriptAsset("s:prefab", "Files/prefab.js"),
        scriptAsset("s:meshctl", "Files/meshctl.js"), scriptAsset("s:meshbuild", "Files/meshbuilder.js"), scriptAsset("s:proctex", "Files/proctex.js"), scriptAsset("s:ml", "Files/ml.js"), scriptAsset("s:child", "Files/childscript.js"), scriptAsset("s:textfill", "Files/textfill.js"), scriptAsset("s:filepick", "Files/filepick.js"), scriptAsset("s:expr", "Files/expr.js"), scriptAsset("s:copy", "Files/copydriver.js"),
        scriptAsset("s:prefixed", "Files/prefixed.js"), scriptAsset("s:handled", "Files/handled.js"), scriptAsset("s:inset", "Files/inset.js"), scriptAsset("s:audio", "Files/audio.js"), scriptAsset("s:hint", "Files/hint.js"), scriptAsset("s:photo", "Files/photo.js"), scriptAsset("s:tween", "Tween/Fake"),
        scriptAsset("s:usetween", "Files/usesTween.js"),
    };
    QJsonArray objects{object("o:cam", "Camera",
                              {item({val("uid", "c:cam"), val("type", "Component.Camera"), val("isenabled", true)})},
                              {object("o:image", "Picture",
                                      {item({val("uid", "c:image"), val("type", "Component.Image"), val("isenabled", true),
                                             grp("materials", {item({ref("material", "m:1")})})})})})};
    for (const auto &entry : scriptObjects)
        objects.append(entry);
    return {grp("assets", assets), grp("sceneobjects", objects)};
}

static QByteArray wrap(const QByteArray &source)
{
    static const char key[] = "&ar{&m'6M6$_'lwecHk.fpZ5eVc\"1]&s";
    QByteArray data("\x02\x00\x00\x00", 4);
    for (qsizetype i = 0; i < source.size(); ++i)
        data.append(char(source[i] ^ key[i % 32]));
    return data;
}

// The older encrypted form: header version 1, a 23-byte key.
static QByteArray wrapV1(const QByteArray &source)
{
    static const char key[] = "some default@key1k31203";
    QByteArray data("\x01\x00\x00\x00", 4);
    for (qsizetype i = 0; i < source.size(); ++i)
        data.append(char(source[i] ^ key[i % 23]));
    return data;
}

static QByteArray sources(const QString &path)
{
    // A PNG header saying 300 by 200, which is all the host reads of a picture.
    if (path == "Files/picture.png")
        return QByteArray("\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\x01\x2c\0\0\0\xc8", 24);
    if (path == "Files/move.js")
        return "var t = script.getTransform();\n"
               "var start = t.getLocalPosition();\n"
               "t.setLocalPosition(new vec3(start.x + 1, start.y, start.z));\n"
               "t.setLocalRotation(quat.angleAxis(Math.PI / 2, new vec3(0, 0, 1)));\n"
               "var child = script.child.getTransform();\n"
               "var world = child.getWorldPosition();\n"
               "script.picture.mainPass.worldSeen = new vec3(world.x, world.y, world.z);\n"
               "var ahead = t.right;\n"
               "script.picture.mainPass.rightSeen = new vec3(ahead.x, ahead.y, ahead.z);\n"
               "child.setWorldPosition(new vec3(0, 0, 0));\n"
               "var local = child.getLocalPosition();\n"
               "script.picture.mainPass.localSeen = new vec3(local.x, local.y, local.z);\n"
               "this.sharedThing = 7;\n"
               "script.picture.mainPass.globalSeen = new vec2(typeof sharedThing === 'number' ? sharedThing : -1, 0);\n"
               "script.head.getTransform().setLocalScale(new vec3(2, 2, 2));\n"
               "script.head.getTransform().getWorldPosition();\n";
    if (path == "Files/madehead.js")
        return "var head = script.getSceneObject().createComponent('Component.Head');\n"
               "head.faceIndex = 0;\n"
               "head.setAttachmentPointType(AttachmentPointType.CandideCenter);\n"
               "script.picture.mainPass.before = new vec2(head.getFacesCount(), head.getLandmark(62).x);\n"
               "script.createEvent('UpdateEvent').bind(function () {\n"
               "    var lip = head.getLandmark(62);\n"
               "    script.picture.mainPass.lipSeen = new vec3(lip.x, lip.y, head.getFacesCount());\n"
               "});\n";
    if (path == "Files/lipsfix.js")
        return "var mask = script.getSceneObject().getFirstComponent('Component.FaceMaskVisual');\n"
               "var head = script.getSceneObject().createComponent('Component.Head');\n"
               "head.faceIndex = mask.faceIndex;\n"
               "script.createEvent('UpdateEvent').bind(function () {\n"
               "    var gap = head.getPosition2d(62).distance(head.getPosition2d(66)) / (head.getSize().y * 0.5);\n"
               "    script.picture.mainPass.gap = new vec2(mask.faceIndex, gap);\n"
               "});\n";
    if (path == "Files/layers.js")
        return "var camera = script.camera, object = script.getSceneObject();\n"
               "var seen = camera.renderLayer, none = seen.except(seen);\n"
               "script.picture.mainPass.layers = new vec4(seen.__layers, none.isEmpty() ? 1 : 0, object.layer.union(LayerSet.fromNumber(3)).__layers,\n"
               "                                           seen.contains(LayerSet.fromNumber(40)) ? 1 : 0);\n"
               "object.layer = none;\n"
               "script.picture.mainPass.hidden = object.layer.isEmpty() ? 1 : 0;\n";
    if (path == "Files/make.js")
        return "var object = script.getSceneObject();\n"
               "var sound = object.getComponentCount('Component.AudioComponent') > 0 ? null : object.createComponent('Component.AudioComponent');\n"
               "sound.volume = 0.5; sound.play(1);\n"
               "var touch = object.createComponent('Component.TouchComponent'); touch.addMeshVisual(script.picture);\n"
               "var other = object.createComponent('Component.ScriptComponent');\n"
               "other.createEvent('TapEvent').bind(function () {\n"
               "    script.picture.mainPass.tappedThere = new vec2(1, sound.isPlaying() ? 1 : 0);\n"
               "    object.createComponent('Component.FaceMaskVisual');\n"
               "});\n"
               "script.picture.mainMaterial.getPass(0).rootsSeen = new vec3(global.scene.getRootObjectsCount(), scene.isRecording() ? 1 : 0,\n"
               "    scene.getRootObject(0).name === 'Camera' ? 1 : 0);\n"
               "script.picture.mainPass.counts = new vec3(object.getComponentCount('Component.AudioComponent'), object.getComponentCount('Component.Script'), 0);\n"
               "script.picture.mainPass.baseColor = new vec4(0, 1, 0, 1);\n"
               "script.picture.mainPass.tint = new vec4(0, 0, 1, 1);\n"
               "var copy = script.picture.mainMaterial.clone();\n"
               "copy.mainPass.baseColor = new vec4(1, 0, 0, 1);\n"
               "script.picture.mainMaterial = copy;\n";
    if (path == "Files/shares.js")
        return "var box = Rect.create(1, 3, 2, 6);\n"
               "script.setBox = function (left) { box.left = left; };\n"
               "script.told = 'nothing yet';\n";
    if (path == "Files/asks.js")
        return "script.other.setBox(-1);\n"
               "script.other.told = global.deviceInfoSystem.getTargetOS() + '/' + global.deviceInfoSystem.getDeviceModel();\n"
               "var answers = 0;\n"
               "global.assetSystem.downloadDeviceDependentAsset(function () { answers += 10; }, function (id) {\n"
               "    answers += id === 'model' ? 1 : 0;\n"
               "    global.ConfigurationReader.getBooleanAsync('rule', true, function (on) {\n"
               "        script.picture.mainPass.answered = new vec3(answers, on ? 1 : 0, script.other.missing === undefined ? 1 : 0);\n"
               "    });\n"
               "}, 'model');\n"
               "script.picture.mainPass.atStart = new vec2(answers, script.other.told === 'win/' ? 1 : 0);\n"
               "var began = Date.now(), made = new Date().getTime();\n"
               "script.createEvent('UpdateEvent').bind(function () {\n"
               "    script.picture.mainPass.clock = new vec3(Date.now() - began, new Date().getTime() - made, new Date(2020, 0).getFullYear());\n"
               "});\n";
    if (path == "Files/ontap.js")
        return "global.tapRuns = (global.tapRuns || 0) + 1;\n"
               "script.picture.mainPass.tapRuns = new vec2(global.tapRuns, script.cam.type === Camera.Type.Perspective ? 1 : 0);\n"
               "global.touchSystem.touchBlocking = true;\n";
    if (path == "Files/anim.js")
        return "var mixer = script.mixer;\n"
               "script.picture.mainPass.before = new vec3(mixer.getLayers().length, mixer.getLayer('idle').isPlaying() ? 1 : 0, mixer.getLayer('none') ? 1 : 0);\n"
               "mixer.setWeight('idle', 0);\n"
               "mixer.startWithCallback('jump', 0.5, 1, function () { script.picture.mainPass.finished = new vec2(getTime(), 0); });\n"
               "script.createEvent('TapEvent').bind(function () {\n"
               "    var jump = mixer.getLayer('jump');\n"
               "    if (jump.isPlaying()) jump.pause(); else jump.resume();\n"
               "});\n";
    if (path == "Files/old.js")
        return "script.picture.mainPass.fade = new vec2(self.fadeUpSpeed, 1);\n";
    if (path == "Files/oldmixer.js")
        return "var mixer = script.mixer;\n"
               "mixer.start('BaseLayer');\n"
               "script.picture.mainPass.layerCount = new vec2(mixer.getLayers().length, 1);\n";
    if (path == "Files/meshctl.js")
        return "var control = script.mesh.control;\n"
               "control.faceIndex = 2;\n"
               "script.picture.mainPass.meshControl = new vec2(control ? 1 : 0, control.faceIndex);\n";
    if (path == "Files/prefab.js")
        return "var inst = script.prefab.instantiate(script.getSceneObject());\n"
               "var inner = inst.getFirstComponent('Component.ScriptComponent');\n"
               "script.picture.mainPass.prefab = new vec2(inst ? 1 : 0, inner && inner.api ? 1 : 0);\n";
    if (path == "Tween/Fake")
        return "this.TWEEN = { ok: 1 };\n";
    if (path == "Files/usesTween.js")
        return "script.picture.mainPass.tween = new vec2(TWEEN.ok, 1);\n";
    if (path == "Files/older.js")
        return "info('older says hello');\n"
               "var q = quat.angleAxis(Math.PI / 2, new vec3(0, 0, 1));\n"
               "var e = q.toEuler();\n"
               "script.picture.mainPass.older = new vec4(global.deviceInfoSystem.getDeviceClass(), e.z,\n"
               "    script.getTransform().getWorldPosition().x, script.picture.getSceneObject().getFirstComponent('Image') ? 1 : 0);\n"
               "var light = script.light, camera = script.camera;\n"
               "light.renderLayer = light.renderLayer.union(camera.renderLayer);\n"
               "script.picture.mainPass.layers = new vec2(light.renderLayer.isEmpty() ? 0 : 1, camera.renderTarget ? 1 : 0);\n"
               "script.getSceneObject().trigger.isActive();\n"
               "script.child.destroy();\n"
               "script.getSceneObject().setParent(camera.getSceneObject());\n"
               "script.picture.mainPass.lens = new vec2(camera.fov, camera.getSceneObject().getChildrenCount());\n"
               "camera.fov = Math.PI / 2; camera.near = 0.5; camera.far = 200; camera.type = Camera.Type.Orthographic; camera.size = 4;\n";
    if (path == "Files/faces.js")
        return "var first = script.createEvent('MouthOpenedEvent');\n"
               "first.bind(function () { script.picture.mainPass.firstMouth = new vec2(1, 0); });\n"
               "var second = script.createEvent('MouthOpenedEvent');\n"
               "second.faceIndex = 1;\n"
               "second.bind(function () { script.picture.mainPass.secondMouth = new vec2(1, 0); });\n";
    if (path == "Files/look.js")
        return "script.createEvent('UpdateEvent').bind(function () {\n"
               "    var card = script.card.getTransform().forward, hidden = script.hidden.getTransform().forward;\n"
               "    script.picture.mainPass.facing = new vec4(card.x, card.z, hidden.x, hidden.z);\n"
               "    var across = new vec3(1, 0, 0).cross(new vec3(0, 1, 0)), flat = new vec3(1, 2, 3).projectOnPlane(vec3.up());\n"
               "    script.picture.mainPass.maths = new vec4(across.z, flat.x, flat.y, flat.z);\n"
               "    script.card.getComponent('Component.LookAtComponent').aimVectors = LookAtComponent.AimVectors.NegativeZAimYUp;\n"
               "});\n";
    if (path == "Files/lips.js")
        return "script.createEvent('UpdateEvent').bind(function () {\n"
               "    var a = script.upper.getTransform().getWorldPosition(), b = script.lower.getTransform().getWorldPosition();\n"
               "    var pin = script.pin.getTransform().getWorldPosition();\n"
               "    script.picture.mainPass.gap = new vec4(a.distance(b), pin.x, pin.y, pin.z);\n"
               "});\n";
    if (path == "Files/pins.js")
        return "script.createEvent('UpdateEvent').bind(function () {\n"
               "    var one = script.head.getBarycentricPos([new vec2(1.9, 1)]);\n"
               "    var mix = script.head.getBarycentricPos([new vec2(0, 0.5), new vec2(1, 2)]);\n"
               "    var same = script.head.getPosition(1);\n"
               "    script.picture.mainPass.pinned = new vec4(one.x, one.y, one.z, same.x);\n"
               "    script.picture.mainPass.mixed = new vec4(mix.x, mix.y, mix.z, 0);\n"
               "    try { script.head.getBarycentricPos([new vec2(2, 1)]); script.picture.mainPass.past = 1; } catch (e) {}\n"
               "});\n";
    if (path == "Files/swap.js")
        return "var size = new vec2(script.other.getWidth(), script.other.control.getHeight());\n"
               "script.picture.mainPass.sizeSeen = size;\n"
               "script.picture.mainPass.frameSeen = new vec2(script.mask.getWidth(), script.mask.control.getAspect());\n"
               "script.picture.mainMaterial = script.material;\n"
               "script.picture.mainPass.baseTex = script.other;\n"
               "script.picture.stretchMode = StretchMode.Fill;\n"
               "var turned = quat.angleAxis(Math.PI / 2, new vec3(0, 0, 1)).multiplyVec3(new vec3(1, 0, 0));\n"
               "var back = quat.fromEulerAngles(0.3, 0.2, 0.1).multiply(quat.fromEulerAngles(0.3, 0.2, 0.1).invert());\n"
               "var half = quat.slerp(quat.quatIdentity(), quat.angleAxis(1, new vec3(0, 1, 0)), 0.5);\n"
               "script.picture.mainPass.turned = new vec4(turned.x, turned.y, back.w, half.getAngle());\n"
               "script.picture.mainPass.angles = quat.fromEulerAngles(0.3, 0.2, 0.1).toEulerAngles();\n"
               "script.picture.mainPass.sameCall = new vec2(script.getSceneObject().getFirstComponent('Component.Script') ? 1 : 0, 0);\n";
    if (path == "Files/tracer.js")
        return "if (script.segmentation) { script.cam.maskTexture = script.mask; }\n"
               "var color = script.picture.mainPass.baseColor;\n"
               "script.picture.mainPass.baseColor = new vec4(color.r, color.g, color.b, color.a + script.strength);\n";
    if (path == "Files/st.js")
        return "var st = script.getSceneObject().getFirstComponent('Component.ScreenTransform');\n"
               "var s = st.localPointToScreenPoint(new vec2(1, 0));\n"
               "script.picture.mainPass.screenSeen = new vec2(s.x, s.y);\n"
               "var l = st.screenPointToLocalPoint(new vec2(0.5, 0.25));\n"
               "script.picture.mainPass.localSeen = new vec2(l.x, l.y);\n"
               "var w = st.localPointToWorldPoint(new vec2(0, 1));\n"
               "script.picture.mainPass.worldSeen = new vec2(w.x, w.y);\n"
               "var p = st.screenPointToParentPoint(new vec2(0.5, 0.25));\n"
               "script.picture.mainPass.parentSeen = new vec2(p.x, p.y);\n"
               "st.anchors.setCenter(new vec2(0.5, 0.25));\n"
               "var taps = 0, starts = 0, ends = 0;\n"
               "script.createEvent('TapEvent').bind(function () { script.picture.mainPass.taps = ++taps; });\n"
               "script.createEvent('TouchStartEvent').bind(function () { script.picture.mainPass.starts = ++starts; });\n"
               "script.createEvent('TouchEndEvent').bind(function () { script.picture.mainPass.ends = ++ends; });\n";
    if (path == "Files/bad.js")
        return "print('before');\nscript.picture.getTransform().getWorldInverse();\nprint('after');\n";
    if (path == "Files/photo.js")
        return "script.texture.control.showImagePicker();\n"
               "script.texture.control.setImageChangedCallback(function () { print('picture changed'); });\n";
    if (path == "Files/hint.js")
        return "script.hints.showHint('lens_hint_open_your_mouth', 2.5);\nscript.hints.hideHint('lens_hint_open_your_mouth');\n"
               "script.getSceneObject().createComponent('Component.HintsComponent').showHint('lens_hint_tap', 1.5);\n"
               "script.createEvent('CameraFrontEvent').bind(function () {\n"
               "    script.getSceneObject().createComponent('Component.HintsComponent').showHint('lens_hint_blink', 2.0);\n"
               "});\n";
    if (path == "Files/audio.js")
        return "script.audio.play(-1);\nscript.audio.volume = 0.25;\nscript.audio.stop();\n";
    if (path == "Files/inset.js")
        return "script.picture.faceRegionIndices = [58, 25, 26, 111, 6, 112, 59];\n";
    if (path == "Files/handled.js")
        return "script.createEvent('TapEvent').bind(function () { script.picture.mainPass.scriptTap = true; });\n"
               "script.button.onTouchStart.add(function (e) { script.picture.mainPass.handlerStart = e.getTypeName(); });\n"
               "script.button.onTap.add(function (e) { script.picture.mainPass.handlerTap = e.getTouchPosition().x; });\n"
               "script.createEvent('TouchMoveEvent').bind(function (e) { script.picture.mainPass.moved = e.getTouchPosition().y; });\n"
               "script.button.onTouchMove.add(function (e) { script.picture.mainPass.handlerMoved = e.getTouchPosition().x; });\n"
               "script.target.onDisabled.add(function () { script.picture.mainPass.disabled = true; });\n"
               "script.target.onEnabled.add(function () { script.picture.mainPass.enabledAgain = true; });\n"
               "script.target.enabled = false;\n"
               "script.target.enabled = true;\n";
    if (path == "Files/prefixed.js")
        return "script.createEvent('SceneEvent.OnEnableEvent').bind(function () { script.picture.mainPass.enableRan = true; });\n"
               "var frames = 0;\n"
               "script.createEvent('SceneEvent.UpdateEvent').bind(function () { script.picture.mainPass.prefixedFrames = ++frames; });\n"
               "script.createEvent('SceneEvent.MouthWasJustOpenedEvent').bind(function () { script.picture.mainPass.justOpened = true; });\n"
               "script.createEvent('MouthOpenedEvent').bind(function () { script.picture.mainPass.opened = true; });\n"
               "script.createEvent('CameraFrontEvent').bind(function () { script.picture.mainPass.frontRan = true; });\n"
               "script.createEvent('SnapRecordStartEvent').bind(function () {});\n";
    if (path == "Files/events.js")
        return "script.createEvent('OnStartEvent').bind(function () { script.picture.enabled = false; });\n"
               "script.createEvent('UpdateEvent').bind(function () { script.picture.mainPass.baseColor = new vec4(0, 0, 0, getTime()); });\n"
               "script.createEvent('TapEvent').bind(function (tap) {\n"
               "    var at = tap.getTapPosition();\n"
               "    script.picture.mainPass.tapped = new vec2(at.x, at.y);\n"
               "});\n"
               "script.createEvent('SnapRecordStartEvent').bind(function () {});\n"
               "var later = script.createEvent('DelayedCallbackEvent');\n"
               "later.bind(function () { script.picture.enabled = true; script.getSceneObject().enabled = false; });\n"
               "later.reset(0.05);\n"
               "var frames = 0;\n"
               "script.createEvent('LateUpdateEvent').bind(function () { if (++frames === 3) script.picture.noSuchMember(); });\n"
               "script.api.double = function (x) { return 2 * x; };\n";
    if (path == "Files/api.js")
        return "if (script.list.length !== 2 || script.list[1] !== 3 || script.items[0].name !== 'Mask') throw new Error('arrays');\n"
               "var other = script.getSceneObject().getParent().getChild(0).getComponent('Component.ScriptComponent');\n"
               "script.material.mainPass.strength = other.api.double(script.picture.getSceneObject().getComponentCount('Component.Image'));\n";
    // What a wig's smoothing script does: a second colour attachment on a camera, and a new
    // object with a camera and a post effect drawn after it.
    if (path == "Files/camera.js")
        return "var list = script.cam.colorRenderTargets;\n"
               "if (Camera.getSupportedColorRenderTargetCount() > 1) {\n"
               "  list.push(Camera.createColorRenderTarget());\n"
               "  list[1].clearColorOption = ClearColorOption.CustomColor;\n"
               "  list[1].clearColor = new vec4(0.5, 0.5, 1, 0);\n"
               "  list[1].targetTexture = script.second;\n"
               "  script.cam.renderOrder += 1;\n"
               "  var made = scene.createSceneObject('Smoother');\n"
               "  made.setRenderLayer(31);\n"
               "  var camera = made.createComponent('Component.Camera');\n"
               "  camera.colorRenderTargets[0].targetTexture = script.second;\n"
               "  camera.renderLayer = LayerSet.fromNumber(31);\n"
               "  camera.renderOrder = 7;\n"
               "  var effect = made.createComponent('Component.PostEffectVisual');\n"
               "  effect.addMaterial(script.look);\n"
               "}\n"
               // A render target of the script's own, a quarter the size, that a camera draws into.
               "var provider = scene.createResourceProvider('RenderTargetProvider');\n"
               "provider.useScreenResolution = false;\n"
               "var own = assetSystem.createAsset('Texture');\n"
               "own.control = provider;\n"
               "provider.resolution = new vec2(90, 160);\n"
               "provider.inputTexture = script.second;\n"
               "var small = script.getSceneObject().createComponent('Camera');\n"
               "small.renderTarget = own;\n"
               "var pass = scene.createSceneObject('').createComponent('PostEffectVisual');\n"
               "pass.mainMaterial = script.look;\n"
               "pass.setRenderOrder(4);\n"
               "script.cam.colorRenderTargets = list;\n"
               "script.picture.mainPass.seen = new vec2(list.length, scene.getRootObjectsCount());\n";
    if (path == "Files/meshbuilder.js")
        return "var b = new MeshBuilder([{name: 'position', components: 3}, {name: 'texture0', components: 2}]);\n"
               "b.topology = MeshTopology.Triangles;\n"
               "b.indexType = MeshIndexType.UInt16;\n"
               "b.appendVerticesInterleaved([0, 0, 0, 0, 0]);\n"
               "b.appendIndices([0]);\n"
               "var mesh = b.getMesh();\n"
               "b.appendVerticesInterleaved([1, 1, 1, 1, 0]);\n"
               "b.appendIndices([1]);\n"
               "b.appendVerticesInterleavedFromTypedArray(new Float32Array([2, 2, 2, 1, 1, 9, 9, 9, 9, 9]), 5);\n"
               "b.appendIndicesFromTypedArray(new Uint16Array([2, 7]), 1);\n"
               "b.updateMesh();\n"
               "script.visual.mesh = b.getMesh();\n"
               "var made = scene.createSceneObject('stroke').createComponent('Component.MeshVisual');\n"
               "made.mesh = b.getMesh();\n"
               "var turned = vec3.slerp(new vec3(2, 0, 0), new vec3(0, 4, 0), 0.5), same = vec3.slerp(vec3.up(), vec3.up(), 0.5);\n"
               "script.picture.mainPass.turned = new vec4(turned.x, turned.y, turned.length, same.y);\n"
               "script.picture.mainPass.counts = new vec2(b.getMesh().getVerticesCount(), b.getMesh().getIndicesCount());\n";
    if (path == "Files/proctex.js")
        return "var p = ProceduralTextureProvider.create(4, 2, Colorspace.RGBA);\n"
               "p.control.setPixels(0, 0, 4, 2, new Uint8Array(32));\n"
               "p.control.setPixels(0, 0, 1, 1, new Uint8Array([1, 2, 3, 4]));\n"
               "script.picture.mainPass.tex = p;\n";
    if (path == "Files/ml.js")
        return "var builder = MachineLearning.createInputBuilder();\n"
               "builder.setName('cond');\n"
               "builder.setShape(new vec3(1, 1, 4));\n"
               "var placeholder = builder.build();\n"
               "placeholder.data.set([2, 3]);\n"
               "var out = MachineLearning.createOutputBuilder().setName('picture').setOutputMode(MachineLearning.OutputMode.Texture).build();\n"
               "var numbers = MachineLearning.createOutputBuilder().setName('numbers').build();\n"
               "var ml = script.getSceneObject().createComponent('Component.MLComponent');\n"
               "var loaded = 0;\n"
               "ml.onLoadingFinished = function () { loaded = ml.getOutput('picture').texture ? 1 : 0; };\n"
               "ml.build([placeholder, out, numbers]);\n"
               "script.picture.mainPass.seen = new vec2(placeholder.data[1] + placeholder.data.length, placeholder.name === 'cond' ? 1 : 0);\n"
               "script.createEvent('UpdateEvent').bind(function () {\n"
               "    script.picture.mainPass.later = new vec2(loaded, numbers.data.length ? numbers.data[1] : -1);\n"
               "});\n";
    if (path == "Files/childscript.js")
        return "script.api.made = (script.api.made || 0) + 1;\n";
    if (path == "Files/copydriver.js")
        return "var copy = script.getSceneObject().copyWholeHierarchy(script.child);\n"
               "var api = copy.getFirstComponent('Component.ScriptComponent').api;\n"
               "script.picture.mainPass.seen = new vec2(api.made || 0, copy.getChildrenCount());\n";
    if (path == "Files/textfill.js")
        return "var fill = script.text.textFill;\n"
               "var colour = fill.color;\n"
               "colour.w = 0.5;\n"
               "fill.color = colour;\n"
               "script.picture.mainPass.seen = new vec2(global.localizationSystem.getLanguage() === 'en' ? 1 : 0,\n"
               "                                              fill.color === fill && fill.w === 0.5 ? 1 : 0);\n"
               "script.picture.mainPass.words = new vec2(script.text.text === 'Before' ? 1 : 0, script.text.size);\n"
               "script.text.text = 'After'; script.text.size = 30;\n"
               "script.text.outlineSettings.enabled = true; script.text.outlineSettings.fill.color = new vec4(1, 0, 0, 1);\n";
    if (path == "Files/filepick.js")
        return "script.picture.mainPass.baseTex.control.setFilePickedCallback(function () {});\n"
               "script.picture.mainPass.seen = new vec2(1, 0);\n";
    if (path == "Files/expr.js")
        return "script.picture.mainPass.atStart = new vec2(script.head.getExpressionWeightByName('EyeBlinkLeft'), 0);\n"
               "function onUpdate() {\n"
               "    script.picture.mainPass.atUpdate = new vec2(script.head.getExpressionWeightByName('EyeBlinkLeft'),\n"
               "                                                   script.head.getExpressionWeightByName('EyeBlinkRight'));\n"
               "}\n"
               "script.createEvent('UpdateEvent').bind(onUpdate);\n"
               "script.createEvent('BlinkStartedEvent').bind(function () {});\n";
    if (path == "Files/throws.js")
        return "var a = 1;\nundefinedFunction();\n";
    if (path == "Files/wrapped.ls")
        return wrap("script.picture.mainPass.baseColor = new vec4(0, 1, 0, 1);\n");
    return {};
}

static const LensScriptWrite *find(const LensScriptResult &result, const char *name, int skip = 0)
{
    for (const auto &write : result.writes)
        if (write.name == name && skip-- == 0)
            return &write;
    return nullptr;
}

static void decoding()
{
    check(decodeLensScript(QByteArray::fromHex("02000000094e5256")) == "// -", "a prefix taken from an archive script decodes");
    check(decodeLensScript(wrap("var a = 1;\n// \xc3\xa9\n")) == "var a = 1;\n// \xc3\xa9\n", "decoding spans UTF-8 text");
    check(decodeLensScript(QByteArray("\x03\x00\x00\x00zz", 6)).isEmpty(), "another version word is rejected");
    check(decodeLensScript(QByteArray("\x02\x00\x00\x00&", 5)).isEmpty(), "control characters are rejected");
    check(decodeLensScript(wrapV1("// WorldObjectController.js\n// Event: Lens Initialized\n")) ==
              "// WorldObjectController.js\n// Event: Lens Initialized\n",
          "a version 1 script decodes with the older key");
    check(decodeLensScript(QByteArray("\x01\x00\x00\x00zz", 6)).isEmpty(), "version 1 control characters are rejected");
}

static void tracer()
{
    const auto records = scene({object("o:script", "Controller",
        {scriptComponent("c:script", "s:tracer",
                         {item({val("type", "Value.BoolValue"), val("uid", "v:1"), val("type", "Value.BoolValue"),
                                val("uid", "v:1"), val("value", true)}), // the older layout repeats type and uid
                          item({val("uid", "v:2"), val("type", "Value.FloatValue"), val("value", 0.5)})},
                         {input("segmentation", "Value.BoolValue", "v:1"), input("strength", "Value.FloatValue", "v:2"),
                          input("picture", "Component.Image", "c:image"), input("cam", "Component.Camera", "c:cam"),
                          input("mask", "Asset.Texture", "t:1")})})});
    LensScriptResult result;
    QString error;
    check(runLensScripts(records, sources, 0, result, error), "the tracer scene runs");
    check(result.runs.size() == 1 && result.runs[0].error.isEmpty() && result.runs[0].waiting.isEmpty() &&
              result.runs[0].object == "Controller",
          "a startup-only script runs to the end");
    const auto *mask = find(result, "maskTexture"), *color = find(result, "baseColor");
    check(mask && mask->kind == "property" && mask->target == "c:cam" && mask->type == "Component.Camera" &&
              mask->value.toObject().value("ref") == "t:1",
          "an asset assigned to a component is recorded by UID");
    check(color && color->kind == "componentPass" && color->target == "c:image" && color->material == "m:1" &&
              color->value == QJsonArray{1, 1, 1, 0.75},
          "a pass write sees the stored value and the script's inputs");

    LensDrawList draws;
    LensImageEffect image;
    image.component = "c:image";
    image.materialUid = "m:1";
    GpuPass pass;
    pass.uniforms.append({"baseColor", {1, 1, 1, 0.25f}});
    image.passes.append(pass);
    draws.imageEffects["c:image"].append(image);
    LensPostEffect unrelated;
    unrelated.materialUid = "m:2";
    unrelated.passes.append(pass);
    draws.postEffects["c:other"].append(unrelated);
    applyScriptWrites(result, draws);
    check(draws.imageEffects["c:image"][0].passes[0].uniforms[0].values == QList<float>({1, 1, 1, 0.75f}),
          "a pass write replaces the uniform of visuals using that material");
    check(draws.postEffects["c:other"][0].passes[0].uniforms[0].values == QList<float>({1, 1, 1, 0.25f}),
          "other materials are left alone");
    check(color->applied && !mask->applied, "only numeric pass writes are marked applied");
}

static void failuresAndEvents()
{
    const QJsonArray picture{input("picture", "Component.Image", "c:image")};
    const auto records = scene({object("o:scripts", "Scripts", {},
        {object("o:a", "Events", {scriptComponent("c:events", "s:events", {}, picture)}),
         object("o:b", "Bad", {scriptComponent("c:bad", "s:bad", {}, picture)}),
         object("o:c", "Api", {scriptComponent("c:api", "s:api",
                                               {item({val("uid", "v:list"), val("type", "Value.FloatArrayValue"),
                                                      grp("value", {item({val("value", 2)}), item({val("value", 3)})})}),
                                                item({val("uid", "v:items"), val("type", "Value.SerializableArrayValue"),
                                                      grp("value", {item({ref("value", "t:1")})})})},
                                               {input("picture", "Component.Image", "c:image"),
                                                                    input("material", "Asset.Material", "m:1"),
                                                                    input("list", "Value.FloatArrayValue", "v:list"),
                                                                    input("items", "Value.SerializableArrayValue", "v:items")})}),
         object("o:d", "Off", {scriptComponent("c:off", "s:tracer", {}, picture, false)}),
         object("o:e", "Wrapped", {scriptComponent("c:wrapped", "s:wrapped", {}, picture)}),
         object("o:f", "Missing", {scriptComponent("c:missing", "s:absent", {}, picture)}),
         object("o:g", "Throws", {scriptComponent("c:throws", "s:throws", {}, picture)})})});
    LensScriptResult result;
    QString error;
    check(runLensScripts(records, sources, 0, result, error), "the scene with several scripts runs");
    check(result.runs.size() == 6, "a disabled script component is not run");
    if (result.runs.size() != 6)
        return;
    const auto &events = result.runs[0], &bad = result.runs[1], &api = result.runs[2], &wrapped = result.runs[3],
               &missing = result.runs[4];
    check(events.error.isEmpty() && events.waiting == QStringList{"SnapRecordStartEvent"},
          "only an event the host never fires is listed as waiting");
    const auto *enabled = find(result, "enabled");
    check(enabled && enabled->target == "c:image" && enabled->value == false, "OnStartEvent callbacks run after startup");
    check(bad.error == "Unsupported API: Transform.getWorldInverse" &&
              bad.prints == QStringList{"before"},
          "an unprovided member stops the script and is named");
    const auto *strength = find(result, "strength");
    check(api.error.isEmpty() && strength && strength->kind == "materialPass" && strength->target == "m:1" &&
              strength->value == 2,
          "scene navigation, script.api and material assets work across scripts");
    check(wrapped.error.isEmpty() && find(result, "baseColor") && find(result, "baseColor")->value == QJsonArray{0, 1, 0, 1},
          "a wrapped .ls source is decoded before it runs");
    check(!missing.error.isEmpty(), "a script whose source is missing is reported");
    check(result.runs[5].error.contains("undefinedFunction"), "a script's own error is reported");
    check(!find(result, "baseColor", 1), "the UpdateEvent callback does not run at startup");
}

// Event names written the newer way ("SceneEvent.UpdateEvent"), the "Just" face
// events, OnEnableEvent and the camera event: all of them name what the host fires.
static void prefixedEvents()
{
    const QJsonArray picture{input("picture", "Component.Image", "c:image")};
    const auto records = scene({object("o:p", "Prefixed", {}, {object("o:pp", "Prefix", {scriptComponent("c:prefixed", "s:prefixed", {}, picture)})})});
    LensScriptHost host;
    QString error;
    check(host.start(records, sources, 0, error), "a script with prefixed events starts");
    if (host.result().runs.isEmpty())
        return;
    check(host.result().runs[0].waiting == QStringList{"SnapRecordStartEvent"}, "only the unsupported event is waiting");
    const auto *enable = find(host.result(), "enableRan");
    check(enable && enable->value.toBool(), "OnEnableEvent fires at start");
    check(find(host.result(), "frontRan") != nullptr, "the camera event fires at start");
    check(host.update(1.0 / 30, 1.0 / 30, error), "the prefixed script takes a frame");
    const auto *frames = find(host.result(), "prefixedFrames");
    check(frames && frames->value.toInt() == 1, "a SceneEvent.UpdateEvent callback runs each frame");
    check(host.faceEvent("MouthOpenedEvent", 0, error), "a mouth event is delivered");
    check(find(host.result(), "opened") && find(host.result(), "justOpened"),
          "the Just form of a face event fires with the plain form");
}

// Interaction components' handlers (onTap, onTouchStart) and a scene object's
// onEnabled/onDisabled get the same gestures the script's own events do.
static void handledEvents()
{
    const QJsonArray picture{input("picture", "Component.Image", "c:image")};
    const QJsonArray inputs{input("picture", "Component.Image", "c:image"),
                            input("button", "Component.InteractionComponent", "c:interact"),
                            input("target", "SceneObject", "o:target")};
    const auto records = scene({
        object("o:held", "Held", {}, {object("o:h", "Handled",
            {scriptComponent("c:handled", "s:handled", {}, inputs)}),
            object("o:button", "Button", {item({val("uid", "c:interact"), val("type", "Component.InteractionComponent"),
                                                val("isenabled", true)})}),
            object("o:target", "Target", {})})});
    LensScriptHost host;
    QString error;
    check(host.start(records, sources, 0, error), "a script with handlers starts");
    if (host.result().runs.isEmpty())
        return;
    check(host.result().runs[0].error.isEmpty() && host.result().runs[0].waiting.isEmpty(), "no handler is an unsupported event");
    check(find(host.result(), "disabled") && find(host.result(), "disabled")->value.toBool(), "onDisabled fires when the object is disabled");
    check(find(host.result(), "enabledAgain") && find(host.result(), "enabledAgain")->value.toBool(), "onEnabled fires when it is enabled again");
    check(host.tap(0.3, 0.7, error), "a tap is delivered");
    const auto *handler = find(host.result(), "handlerTap");
    check(handler && std::abs(handler->value.toDouble() - 0.3) < 1e-9, "an interaction component's onTap gets the position");
    const auto *start = find(host.result(), "handlerStart");
    check(start && start->value.toString() == "TouchStartEvent", "its onTouchStart gets the event type");
    check(find(host.result(), "scriptTap") != nullptr, "the script's own TapEvent also fires");
    check(host.touch(0, 0.1, 0.2, error) && host.touch(1, 0.4, 0.6, error) && host.touch(2, 0.4, 0.6, error),
          "a drag is delivered as three touches");
    const auto *moved = find(host.result(), "moved");
    check(moved && std::abs(moved->value.toDouble() - 0.6) < 1e-9, "a TouchMoveEvent callback gets the position");
    const auto *handlerMoved = find(host.result(), "handlerMoved");
    check(handlerMoved && std::abs(handlerMoved->value.toDouble() - 0.4) < 1e-9,
          "an interaction component's onTouchMove gets the position");
}

// A plain array a script writes (a FaceInset's region) reaches the write list as a list.
static void arrayWrites()
{
    const QJsonArray inputs{input("picture", "Component.Image", "c:image")};
    const auto records = scene({object("o:i", "Inset", {}, {object("o:is", "Script", {scriptComponent("c:inset", "s:inset", {}, inputs)})})});
    LensScriptHost host;
    QString error;
    check(host.start(records, sources, 0, error), "a script writing an array starts");
    bool found = false;
    for (const auto &write : host.result().writes) {
        if (write.name != "faceRegionIndices")
            continue;
        found = true;
        const auto values = write.value.toArray();
        check(values.size() == 7 && values.at(0).toInt() == 58 && values.at(6).toInt() == 59,
              "the region's indices are written as a list");
    }
    check(found, "the array write is recorded as a list");
}

// The sounds a script asks for: auto-play, play with looping, a volume change and a stop.
static void audioActions()
{
    const QJsonArray audio{input("audio", "Component.AudioComponent", "c:audio")};
    const auto records = scene({object("o:a", "Sound", {
        item({val("uid", "c:audio"), val("type", "Component.AudioComponent"), val("isenabled", true),
              grp("audiotrack", {val("uid", "a:snd")}), val("volume", 0.5), val("autoPlay", true)}),
        scriptComponent("c:audioscript", "s:audio", {}, audio)})});
    LensScriptHost host;
    QString error;
    check(host.start(records, sources, 0, error), "a script with sound starts");
    const auto sounds = host.takeAudio();
    check(sounds.size() >= 4, "the sounds are recorded");
    if (sounds.size() < 4)
        return;
    check(sounds[0].action == "play" && sounds[0].path == "//Resources/sound.mp3" && std::abs(sounds[0].volume - 0.5f) < 1e-6f,
          "the auto-play track starts with its path and volume");
    check(sounds[1].action == "play" && sounds[1].loop, "play(-1) asks for a loop");
    check(sounds[2].action == "volume" && std::abs(sounds[2].volume - 0.25f) < 1e-6f, "the volume change is recorded");
    check(sounds[3].action == "stop", "the stop is recorded");
    check(host.takeAudio().isEmpty(), "the sounds are taken once");
}

// A Lens's HintsComponent calls become captions for the window.
static void hintActions()
{
    const QJsonArray inputs{input("hints", "Component.HintsComponent", "c:hints")};
    const auto records = scene({object("o:h", "Hints", {
        item({val("uid", "c:hints"), val("type", "Component.HintsComponent"), val("isenabled", true)}),
        scriptComponent("c:hintscript", "s:hint", {}, inputs)})});
    LensScriptHost host;
    QString error;
    check(host.start(records, sources, 0, error), "a script with hints starts");
    const auto hints = host.takeHints();
    check(hints.size() == 4, "the show, hide, a made component's show and the camera event's are recorded");
    if (hints.size() < 4)
        return;
    check(hints[0].action == "show" && hints[0].id == "lens_hint_open_your_mouth" && std::abs(hints[0].seconds - 2.5) < 1e-9,
          "the show names its hint and duration");
    check(hints[1].action == "hide" && hints[1].id == "lens_hint_open_your_mouth", "the hide names its hint");
    check(hints[2].action == "show" && hints[2].id == "lens_hint_tap", "a HintsComponent a script makes shows too");
    check(hints[3].action == "show" && hints[3].id == "lens_hint_blink", "a camera event's hint is recorded");
}

// A texture's picture picker: the request reaches the app, and the choice runs its callback.
static void photoActions()
{
    const QJsonArray inputs{input("texture", "Asset.Texture", "t:1")};
    const auto records = scene({object("o:p", "Photo", {scriptComponent("c:photo", "s:photo", {}, inputs)})});
    LensScriptHost host;
    QString error;
    check(host.start(records, sources, 0, error), "a script with an image picker starts");
    const auto photos = host.takePhotos();
    check(photos.size() == 1 && photos[0].texture == "t:1" && photos[0].action == "show",
          "the picker request names the texture");
    check(host.imagePicked("t:1", error), "a chosen picture is delivered");
    check(host.result().runs[0].prints.contains("picture changed"), "the changed callback runs");
}

// Frames: update events, a delayed callback, and a script that fails part way.
static void frames()
{
    const QJsonArray picture{input("picture", "Component.Image", "c:image")};
    const auto records = scene({object("o:a", "Events", {scriptComponent("c:events", "s:events", {}, picture)})});
    LensScriptHost host;
    QString error;
    check(host.start(records, sources, 0, error), "the host starts");
    auto states = scriptEnabledStates(host.result());
    check(states.size() == 1 && states.value("c:image", true) == false, "enabled writes are collected by UID");
    check(!find(host.result(), "tapped"), "no tap callback runs before a tap");
    check(host.tap(0.25, 0.75, error) && host.result().runs[0].error.isEmpty(), "a tap is delivered");
    const auto *tapped = find(host.result(), "tapped");
    check(tapped && tapped->value == QJsonArray{0.25, 0.75}, "the TapEvent callback gets the tap's position");
    check(host.update(1.0 / 30, 1.0 / 30, error) && host.result().runs[0].error.isEmpty(), "the first frame runs");
    const auto *color = find(host.result(), "baseColor");
    check(color && color->value.toArray().at(3).toDouble() > 0.03, "UpdateEvent callbacks run each frame with the frame time");
    check(scriptEnabledStates(host.result()).value("c:image", true) == false, "a delayed callback waits for its time");
    check(host.update(2.0 / 30, 1.0 / 30, error), "the second frame runs");
    states = scriptEnabledStates(host.result());
    check(states.value("c:image", false) == true && states.value("o:a", true) == false,
          "a delayed callback fires once its time has passed, and the last enabled write wins");
    const int kept = int(host.result().writes.size());
    check(host.update(3.0 / 30, 1.0 / 30, error) && host.result().runs[0].error.contains("noSuchMember"),
          "a failure during a later frame is reported");
    // The colour its update callback writes each frame (the time in its last part) stops changing.
    const QJsonValue atFailure = find(host.result(), "baseColor") ? find(host.result(), "baseColor")->value : QJsonValue();
    check(host.update(4.0 / 30, 1.0 / 30, error) && find(host.result(), "baseColor") && find(host.result(), "baseColor")->value == atFailure &&
              std::abs(atFailure.toArray().at(3).toDouble() - 3.0 / 30) < 1e-9,
          "a failed script gets no further callbacks");
    check(int(host.result().writes.size()) == kept, "a value written every frame is kept once");
    for (const auto &write : host.result().writes)
        if (write.name == "enabled")
            check(write.applied, "collected enabled writes are marked applied");
}

// A script that gives a visual another material, a texture and a stretch mode.
static void sceneWrites()
{
    const auto records = scene({object("o:s", "Swap",
                                       {scriptComponent("c:swap", "s:swap", {},
                                                        {input("picture", "Component.Image", "c:image"), input("material", "Asset.Material", "m:2"),
                                                         input("other", "Asset.Texture", "t:2"), input("mask", "Asset.Texture", "t:1")})})});
    LensScriptResult result;
    QString error;
    check(runLensScripts(records, sources, 0, result, error) && result.runs.size() == 1 && result.runs[0].error.isEmpty(),
          "the swapping script runs");
    const auto *size = find(result, "sizeSeen"), *frame = find(result, "frameSeen");
    check(size && size->value == QJsonArray{300, 200}, "a picture file's size is read from its header");
    check(frame && frame->value.toArray().at(0) == 1280 && std::abs(frame->value.toArray().at(1).toDouble() - 1280.0 / 720) < 1e-9,
          "other textures are frame-sized");
    const LensSceneWrites writes = scriptSceneWrites(result);
    check(writes.componentMaterials.value("c:image") == "m:2", "a visual's new material is collected");
    check(writes.materialTextures.value("m:2").value("baseTex") == "t:2" && !writes.materialTextures.contains("m:1"),
          "a texture set after the switch lands on the new material's pass");
    check(writes.componentStretch.value("c:image", -1) == 1, "a stretch mode is collected");
    for (const auto &write : result.writes)
        if (write.name == "mainMaterial" || write.name == "baseTex" || write.name == "stretchMode")
            check(write.applied, "collected scene writes are marked applied");
    check(writes != LensSceneWrites() && LensSceneWrites().isEmpty(), "scene writes compare");
    const auto *turned = find(result, "turned"), *same = find(result, "sameCall");
    const QJsonArray t = turned ? turned->value.toArray() : QJsonArray{9, 9, 9, 9};
    check(std::abs(t.at(0).toDouble()) < 1e-9 && std::abs(t.at(1).toDouble() - 1) < 1e-9, "a quaternion turns a vector");
    check(std::abs(t.at(2).toDouble() - 1) < 1e-9 && std::abs(t.at(3).toDouble() - 0.5) < 1e-9,
          "quaternions invert, multiply and interpolate");
    check(same && same->value.toArray().at(0) == 1, "getFirstComponent is getComponent");
    const auto *angles = find(result, "angles");
    const QJsonArray e = angles ? angles->value.toArray() : QJsonArray{9, 9, 9};
    check(std::abs(e.at(0).toDouble() - 0.3) < 1e-9 && std::abs(e.at(1).toDouble() - 0.2) < 1e-9 && std::abs(e.at(2).toDouble() - 0.1) < 1e-9,
          "a rotation gives back the angles it was made from");
}

// A script that reads and moves objects.
static void transformWrites()
{
    QJsonObject mover = object("o:mover", "Mover",
                               {scriptComponent("c:move", "s:move", {},
                                                {input("picture", "Component.Image", "c:image"), input("child", "SceneObject", "o:child"),
                                                 input("head", "SceneObject", "o:head")})},
                               {object("o:child", "Child", {})});
    // The mover starts at (10, 0, 0) with scale 2; its child sits at (0, 3, 0) in it.
    QJsonArray moverFields = mover.value("children").toArray();
    moverFields.append(val("position", QJsonArray{10, 0, 0}));
    moverFields.append(val("scale", QJsonArray{2, 2, 2}));
    for (qsizetype i = 0; i < moverFields.size(); ++i) {
        QJsonObject node = moverFields.at(i).toObject();
        if (node.value("name") != "children")
            continue;
        QJsonArray kids = node.value("children").toArray();
        QJsonObject child = kids.at(0).toObject();
        QJsonArray childFields = child.value("children").toArray();
        childFields.append(val("position", QJsonArray{0, 3, 0}));
        child.insert("children", childFields);
        kids.replace(0, child);
        node.insert("children", kids);
        moverFields.replace(i, node);
    }
    mover.insert("children", moverFields);
    const QJsonObject head = object("o:head", "Head Binding",
                                    {item({val("uid", "c:head"), val("type", "Component.ObjectTracking3D"), val("isenabled", true)})});
    LensScriptResult result;
    QString error;
    check(runLensScripts(scene({mover, head}), sources, 0, result, error) && result.runs.size() == 1, "the moving script runs");
    const auto near = [&](const char *name, double x, double y, double z) {
        const auto *write = find(result, name);
        const QJsonArray v = write ? write->value.toArray() : QJsonArray{99, 99, 99};
        return std::abs(v.at(0).toDouble() - x) < 1e-6 && std::abs(v.at(1).toDouble() - y) < 1e-6 && std::abs(v.at(2).toDouble(z) - z) < 1e-6;
    };
    // After the move: the mover at (11, 0, 0), turned a quarter about z, scale 2. Its child's (0, 3, 0) is 6 along the turned y, which is -x.
    check(near("worldSeen", 5, 0, 0), "a child's world position follows its parent's new place, turn and scale");
    check(near("rightSeen", 0, 1, 0), "an object's right follows its turn");
    check(near("localSeen", 0, 5.5, 0), "a world position is set through the parent's place");
    check(near("globalSeen", 7, 0, 0), "a script file's top-level this is the global object");
    check(result.runs[0].error.isEmpty(),
          "world questions about a tracked object answer with the scene's rest place instead of failing");
    const auto moved = scriptTransforms(result);
    check(moved.value("o:mover").hasPosition && moved.value("o:mover").position == QVector3D(11, 0, 0) && moved.value("o:mover").hasRotation &&
              std::abs(moved.value("o:mover").rotation.scalar() - std::sqrt(0.5f)) < 1e-6f && std::abs(moved.value("o:mover").rotation.z() - std::sqrt(0.5f)) < 1e-6f &&
              !moved.value("o:mover").hasScale,
          "the mover's new place and turn are collected");
    check(moved.value("o:child").hasPosition && (moved.value("o:child").position - QVector3D(0, 5.5f, 0)).length() < 1e-5f,
          "the child's new local place is collected");
    check(moved.value("o:head").hasScale && moved.value("o:head").scale == QVector3D(2, 2, 2), "a tracked object's own scale can still be set");
    for (const auto &write : result.writes)
        if (write.kind == "transform")
            check(write.applied, "collected transform writes are marked applied");
}

// A script that adds components to its object and copies a material.
static void createdThings()
{
    const auto records = scene({object("o:m", "Maker", {scriptComponent("c:make", "s:make", {}, {input("picture", "Component.Image", "c:image")})})});
    LensScriptHost host;
    QString error;
    check(host.start(records, sources, 0, error), "the making script starts");
    check(host.result().runs.size() == 1 && host.result().runs[0].error.isEmpty(), "the making script runs");
    const auto *counts = find(host.result(), "counts");
    check(counts && counts->value == QJsonArray{1, 2, 0}, "created components are found on their object");
    const auto *rootsSeen = find(host.result(), "rootsSeen");
    check(rootsSeen && rootsSeen->value == QJsonArray{2, 0, 1}, "the scene lists its root objects in order, and a material gives its first pass");
    LensSceneWrites writes = scriptSceneWrites(host.result());
    check(writes.materialClones.size() == 1 && writes.materialClones[0].second == "m:1" &&
              writes.componentMaterials.value("c:image") == writes.materialClones[0].first,
          "a copied material is collected and given to the visual");
    // The copy starts with what the original's pass held, then takes its own value.
    const QString copy = writes.materialClones.value(0).first;
    QJsonValue colour, tint;
    for (const auto &write : host.result().writes)
        if (write.kind == "materialPass" && write.target == copy)
            (write.name == "baseColor" ? colour : write.name == "tint" ? tint : colour) = write.value;
    check(tint == QJsonArray{0, 0, 1, 1} && colour == QJsonArray{1, 0, 0, 1},
          "the copy carries what the original's pass held and then takes its own value");
    check(!find(host.result(), "tappedThere"), "an event made on a created script component waits for its event");
    check(host.tap(0.5, 0.5, error), "a tap is delivered");
    const auto *tapped = find(host.result(), "tappedThere");
    check(tapped && tapped->value == QJsonArray{1, 1}, "that event fires, and the sound counts as playing after play");
    check(host.result().runs[0].error == "Unsupported API: SceneObject.createComponent of Component.FaceMaskVisual",
          "a component this host does not make is refused by name");
}

// One script reading what another put on its `script`, and answers the host gives after a script has returned.
static void sharedAndLater()
{
    const auto records = scene({object("o:s", "Shares", {scriptComponent("c:shares", "s:shares", {}, {})}),
                                object("o:q", "Asks", {scriptComponent("c:asks", "s:asks", {},
                                                                       {input("other", "Component.ScriptComponent", "c:shares"),
                                                                        input("picture", "Component.Image", "c:image")})})});
    LensScriptHost host;
    QString error;
    check(host.start(records, sources, 0, error) && host.result().runs.size() == 2 && host.result().runs[0].error.isEmpty() &&
              host.result().runs[1].error.isEmpty(),
          "a script calls and sets what another script put on its component");
    const auto *atStart = find(host.result(), "atStart");
    check(atStart && atStart->value == QJsonArray{0, 1}, "a download's outcome is not told while the script still runs, and the device answers");
    check(host.update(1.0 / 30, 1.0 / 30, error) && !find(host.result(), "answered"), "the failed download is told before the next frame");
    check(host.update(2.0 / 30, 1.0 / 30, error), "the frame after runs");
    const auto *clock = find(host.result(), "clock");
    check(clock && clock->value == QJsonArray{67, 67, 2020}, "the clock scripts read advances with the frames");
    const auto *answered = find(host.result(), "answered");
    check(answered && answered->value == QJsonArray{1, 1, 1},
          "a setting asked for is answered with its default a frame later, and an unset member of a script reads as undefined");
}

// A script that gives a camera a second colour attachment and makes a camera with a post effect.
static void madeCameras()
{
    const auto records = scene({object("o:s", "Smoothing",
                                       {scriptComponent("c:smooth", "s:camera", {},
                                                        {input("cam", "Component.Camera", "c:cam"), input("second", "Asset.Texture", "t:2"), input("picture", "Component.Image", "c:image"),
                                                         input("look", "Asset.Material", "m:2")})})});
    LensScriptHost host;
    QString error;
    check(host.start(records, sources, 0, error) && host.result().runs.size() == 1, "the camera script starts");
    check(host.result().runs[0].error.isEmpty(), qPrintable("the camera script runs: " + host.result().runs[0].error));
    LensSceneWrites writes = scriptSceneWrites(host.result());
    check(writes.made.size() == 7 && writes.made[0].type == "SceneObject" && writes.made[0].name == "Smoother" &&
              writes.made[1].type == "Component.Camera" && writes.made[1].owner == writes.made[0].uid &&
              writes.made[2].type == "Component.PostEffectVisual" && writes.made[2].owner == writes.made[0].uid,
          "a made object, its camera and its post effect are collected in order");
    const auto stored = writes.fields.value("c:cam");
    const auto attachments = stored.value("mrtColorRenderTargets").toObject().value("children").toArray();
    check(attachments.size() == 2 && stored.value("renderOrder").toObject().value("value").toDouble() == 1,
          "the camera's attachments and its new order are stored for the scene");
    QString secondTarget, option, colour;
    if (attachments.size() == 2) {
        for (const auto &entry : attachments[1].toObject().value("children").toArray()) {
            const auto node = entry.toObject();
            if (node.value("name") == "mrtTargetTexture")
                secondTarget = node.value("children").toArray().at(0).toObject().value("value").toString();
            if (node.value("name") == "clearColorOption")
                option = QString::number(node.value("value").toInt());
            if (node.value("name") == "mrtClearColor")
                colour = QString::number(node.value("value").toArray().at(2).toDouble());
        }
    }
    check(secondTarget == "t:2" && option == "2" && colour == "1", "the second attachment names its target and how it starts");
    if (writes.made.size() == 7) {
        // In the order made: the texture, the camera on the script's own object, an object and its post effect.
        const auto texture = writes.made[3], small = writes.made[4], pass = writes.made[6];
        const auto provider = writes.fields.value(texture.uid).value("provider").toObject().value("children").toArray();
        QJsonValue resolution, screen, input, option;
        for (const auto &entry : provider) {
            const auto node = entry.toObject();
            if (node.value("name") == "resolution")
                resolution = node.value("value");
            if (node.value("name") == "useScreenResolution")
                screen = node.value("value");
            if (node.value("name") == "clearColorOption")
                option = node.value("value");
            if (node.value("name") == "inputtexture")
                input = node.value("children").toArray().at(0).toObject().value("value");
        }
        check(texture.type == "Asset.Texture" && resolution == QJsonArray{90, 160} && screen == false && input == "t:2" && option == 3,
              "a made render target keeps the size and the input set after it was given to its texture");
        check(small.type == "Component.Camera" && small.owner == "o:s" &&
                  writes.fields.value(small.uid).value("rendertarget").toObject().value("children").toArray().at(0).toObject().value("value") ==
                      texture.uid,
              "a camera made on the script's own object draws into the made texture");
        check(pass.type == "Component.PostEffectVisual" &&
                  writes.fields.value(pass.uid).value("materials").toObject().value("children").toArray().size() == 1 &&
                  writes.fields.value(pass.uid).value("renderorder").toObject().value("value").toDouble() == 4,
              "a made post effect given a main material has it, and its order");
        const auto camera = writes.fields.value(writes.made[1].uid), effect = writes.fields.value(writes.made[2].uid);
        check(camera.value("renderOrder").toObject().value("value").toDouble() == 7 &&
                  camera.value("renderLayer").toObject().value("value").toDouble() == 2147483648.0 &&
                  writes.fields.value(writes.made[0].uid).value("layer").toObject().value("value").toDouble() == 2147483648.0,
              "the made camera's order and layer, and its object's layer, are stored");
        check(effect.value("materials").toObject().value("children").toArray().size() == 1, "the made post effect has its material");
    }
    const auto *seen = find(host.result(), "seen");
    check(seen && seen->value == QJsonArray{2, 4}, "the script sees its second attachment and the two new root objects");
}

// A script the scene binds to the tap event: its file runs at each tap, not at the start.
static void boundEvents()
{
    QJsonObject component = scriptComponent("c:ontap", "s:tracer", {},
                                            {input("picture", "Component.Image", "c:image"), input("cam", "Component.Camera", "c:cam")});
    QJsonArray fields = component.value("children").toArray();
    for (qsizetype i = fields.size() - 1; i >= 0; --i)
        if (fields.at(i).toObject().value("name") == "includes" || fields.at(i).toObject().value("name") == "events")
            fields.removeAt(i);
    fields.append(grp("includes", {}));
    fields.append(grp("events", {item({grp("event", {val("eventType", "SceneEvent.TapEvent")}), ref("script", "s:ontap")})}));
    component.insert("children", fields);
    LensScriptHost host;
    QString error;
    check(host.start(scene({object("o:t", "Tapper", {component})}), sources, 0, error) && host.result().runs.size() == 1 &&
              host.result().runs[0].error.isEmpty(),
          "a script bound to the tap event starts without running");
    check(!find(host.result(), "tapRuns"), "its file has not run yet");
    check(host.tap(0.5, 0.5, error) && host.tap(0.5, 0.5, error), "two taps are delivered");
    const LensScriptWrite *last = nullptr;
    for (const auto &write : host.result().writes)
        if (write.name == "tapRuns")
            last = &write;
    check(last && last->value == QJsonArray{2, 1}, "the file ran once a tap, and a camera tells its kind");
    check(host.result().runs[0].error.isEmpty(), "the touch system accepts its setting");
}

// A script that drives animation clips.
static void animationClips()
{
    const auto clip = [](const char *name, double from, double to, bool disabled) {
        return item({val("layer", name), val("from", from), val("to", to), val("speedRatio", 1.0), val("weight", 1.0), val("disabled", disabled)});
    };
    const QJsonObject model = object("o:model", "Model",
                                     {item({val("uid", "c:mixer"), val("type", "Component.AnimationMixer"), val("isenabled", true),
                                            val("autoplay", true), grp("clips", {clip("idle", 0, 4, false), clip("jump", 4, 6, true)})})});
    const QJsonObject driver = object("o:d", "Driver",
                                      {scriptComponent("c:anim", "s:anim", {},
                                                       {input("picture", "Component.Image", "c:image"),
                                                        input("mixer", "Component.AnimationMixer", "c:mixer")})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({model, driver}), sources, 0, error) && host.result().runs.size() == 1 && host.result().runs[0].error.isEmpty(),
          "the animating script runs");
    const auto *before = find(host.result(), "before");
    check(before && before->value == QJsonArray{2, 1, 0}, "a mixer lists its layers, and the scene's own clip counts as playing");
    auto clips = scriptClipStates(host.result());
    check(clips.value("c:mixer").size() == 2 && clips["c:mixer"]["idle"].weight == 0 && clips["c:mixer"]["jump"].playing &&
              std::abs(clips["c:mixer"]["jump"].position - 0.5f) < 1e-6f,
          "a started clip is reported at its offset, a weighted one with its weight");
    check(host.update(1.0, 1.0 / 30, error), "a second passes");
    clips = scriptClipStates(host.result());
    check(std::abs(clips["c:mixer"]["jump"].position - 1.5f) < 1e-6f && !find(host.result(), "finished"), "the clip moves with time");
    // A tap pauses it; time passes; another tap lets it go on from where it stood.
    check(host.tap(0.5, 0.5, error) && host.update(5.0, 1.0 / 30, error), "paused across four seconds");
    clips = scriptClipStates(host.result());
    check(!clips["c:mixer"]["jump"].playing && std::abs(clips["c:mixer"]["jump"].position - 1.5f) < 1e-6f, "a paused clip stands still");
    check(host.tap(0.5, 0.5, error) && host.update(5.25, 1.0 / 30, error), "resumed");
    clips = scriptClipStates(host.result());
    check(clips["c:mixer"]["jump"].playing && std::abs(clips["c:mixer"]["jump"].position - 1.75f) < 1e-6f, "a resumed clip goes on from there");
    // It was started for one cycle of two seconds: a quarter of a second more ends it.
    check(host.update(5.6, 1.0 / 30, error), "past the end");
    clips = scriptClipStates(host.result());
    const auto *finished = find(host.result(), "finished");
    check(!clips["c:mixer"]["jump"].playing && std::abs(clips["c:mixer"]["jump"].position - 2.0f) < 1e-6f, "after its cycles a clip stops at its end");
    check(finished && std::abs(finished->value.toArray().at(0).toDouble() - 5.6) < 1e-9, "and its callback is called once");
    for (const auto &write : host.result().writes)
        if (write.kind == "mixer")
            check(write.applied, "collected clip states are marked applied");
}

// An old mixer with no clip list, and an old script that names the script object `self`.
static void oldForms()
{
    const QJsonObject mixer = object("o:oldmixer", "OldMixer",
                                     {item({val("uid", "c:oldmixer"), val("type", "Component.AnimationMixer"), val("isenabled", true)})});
    const QJsonObject user = object("o:olduser", "OldUser",
        QJsonArray{scriptComponent("c:old", "s:old",
                         QJsonArray{item({val("type", "Value.FloatValue"), val("uid", "v:fade"), val("value", 0.25)})},
                          QJsonArray{input("fadeUpSpeed", "Value.FloatValue", "v:fade"), input("picture", "Component.Image", "c:image")})});
    const QJsonObject driver = object("o:olddriver", "OldDriver",
        QJsonArray{scriptComponent("c:olddriver", "s:oldmixer", {},
                         QJsonArray{input("mixer", "Component.AnimationMixer", "c:oldmixer"), input("picture", "Component.Image", "c:image")})});
    LensScriptHost host;
    QString error;
    const bool started = host.start(scene({mixer, user, driver}), sources, 0, error);
    check(started, "the old forms start");
    bool clean = true;
    for (const auto &run : host.result().runs)
        clean = clean && run.error.isEmpty();
    check(clean, "the old script object `self` and the unnamed BaseLayer do not fail a script");
    const auto *fade = find(host.result(), "fade");
    check(fade && fade->value == QJsonArray{0.25, 1}, "an input read through `self` is the script's input");
    const auto *layers = find(host.result(), "layerCount");

    check(layers && layers->value == QJsonArray{1, 1}, "an old mixer with no clips still has its BaseLayer");
}

// A library component's globals exist before the scripts that use them, even when
// the library sits later in the scene.
static void libraryOrder()
{
    const QJsonObject user = object("o:uses", "Uses",
        QJsonArray{scriptComponent("c:uses", "s:usetween", {}, QJsonArray{input("picture", "Component.Image", "c:image")})});
    const QJsonObject library = object("o:lib", "Library",
        QJsonArray{scriptComponent("c:lib", "s:tween", {}, {})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({user, library}), sources, 0, error) && host.result().runs.size() == 2 &&
              host.result().runs[0].error.isEmpty() && host.result().runs[1].error.isEmpty(),
          "a library later in the scene still defines its global first");
    const auto *tween = find(host.result(), "tween");
    check(tween && tween->value == QJsonArray{1, 1}, "the script that uses the library sees its global");
}

// A mesh asset's control is reachable from the asset and accepts a face index.
static void meshControl()
{
    const QJsonObject user = object("o:mesh", "MeshUser",
        QJsonArray{scriptComponent("c:mesh", "s:meshctl", {},
                                   QJsonArray{input("mesh", "Asset.RenderMesh", "rm:1"),
                                              input("picture", "Component.Image", "c:image")})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({user}), sources, 0, error) && host.result().runs.size() == 1 && host.result().runs[0].error.isEmpty(),
          "a mesh asset's control can be written");
    const auto *control = find(host.result(), "meshControl");
    check(control && control->value == QJsonArray{1, 2}, "the mesh control holds the face index");
}

// A prefab instance has a scene object and an empty script component for the template.
static void prefabInstances()
{
    const QJsonObject user = object("o:prefab", "PrefabUser",
        QJsonArray{scriptComponent("c:prefab", "s:prefab", {},
                                   QJsonArray{input("prefab", "Asset.ObjectPrefab", "p:1"),
                                              input("picture", "Component.Image", "c:image")})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({user}), sources, 0, error) && host.result().runs.size() == 1 && host.result().runs[0].error.isEmpty(),
          "instantiating a prefab and asking for its script component runs");
    const auto *prefab = find(host.result(), "prefab");
    check(prefab && prefab->value == QJsonArray{1, 1}, "a prefab instance has an empty script component with an api");
}

// A mesh a script builds: a scene asset with a UID, its data in a record, and a
// visual that points at it.
static void scriptMeshes()
{
    const QJsonObject user = object("o:mb", "MeshBuilderUser",
        {scriptComponent("c:mb", "s:meshbuild", {},
                         {input("visual", "Component.RenderMeshVisual", "c:vis"), input("picture", "Component.Image", "c:image")}),
         item({val("uid", "c:vis"), val("type", "Component.RenderMeshVisual"), val("isenabled", true)})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({user}), sources, 0, error) && host.result().runs.size() == 1 && host.result().runs[0].error.isEmpty(),
          "a script can build a mesh and give it to a visual");
    const LensScriptWrite *mesh = nullptr;
    for (const auto &write : host.result().writes)
        if (write.kind == "mesh")
            mesh = &write;
    check(mesh && mesh->type == "Asset.RenderMesh", "the mesh is described as a mesh asset");
    const auto data = QJsonDocument::fromJson(mesh ? mesh->value.toString().toUtf8() : QByteArray()).object();
    check(data.value("attributes").toArray().size() == 2 && data.value("vertices").toArray().size() == 15 &&
              data.value("indices").toArray().size() == 3 && data.value("vertices").toArray().at(13).toDouble() == 1,
          "its attributes, vertices and indices travel with it, those from typed arrays up to the count given");
    bool madeVisual = false;
    for (const auto &write : host.result().writes)
        if (write.kind == "create" && write.type == "Component.MeshVisual")
            madeVisual = true;
    check(madeVisual, "a mesh visual a script makes is put in the scene");
    const auto *turned = find(host.result(), "turned");
    const auto turnedValues = turned ? turned->value.toArray() : QJsonArray();
    check(turnedValues.size() == 4 && qAbs(turnedValues.at(0).toDouble() - 3 * std::sqrt(0.5)) < 1e-6 &&
              qAbs(turnedValues.at(1).toDouble() - 3 * std::sqrt(0.5)) < 1e-6 && qAbs(turnedValues.at(2).toDouble() - 3) < 1e-6 &&
              turnedValues.at(3).toDouble() == 1,
          "vec3.slerp turns between two directions, and between equal ones stays put");
    bool referenced = false;
    for (const auto &write : host.result().writes)
        if (write.kind == "property" && write.target == "c:vis" && write.name == "mesh" && mesh &&
            write.value.toObject().value("ref").toString() == mesh->target)
            referenced = true;
    check(referenced, "the visual points at the mesh's uid");
    const auto *counts = find(host.result(), "counts");
    check(counts && counts->value == QJsonArray{3, 3}, "the mesh counts its vertices and indices");
}

// A texture a script creates and writes pixels into, given to a material pass.
static void proceduralTextures()
{
    const QJsonObject user = object("o:pt", "TextureUser",
        {scriptComponent("c:pt", "s:proctex", {},
                         {input("picture", "Component.Image", "c:image")})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({user}), sources, 0, error) && host.result().runs.size() == 1 && host.result().runs[0].error.isEmpty(),
          "a script can make a texture and write pixels into it");
    QString uid;
    int writes = 0;
    for (const auto &write : host.result().writes) {
        if (write.kind == "create" && write.type == "Asset.Texture")
            uid = write.target;
        if (write.kind == "proceduralPixels" && write.type == "Asset.Texture")
            ++writes;
    }
    check(!uid.isEmpty() && writes == 2, "both pixel writes are recorded against the made texture");
    const LensSceneWrites scene = scriptSceneWrites(host.result());
    const auto batch = scene.proceduralPixels.value(uid);
    check(batch.size() == 2 && batch.at(0).value("width").toInt() == 4 && batch.at(0).value("height").toInt() == 2 &&
              batch.at(0).value("channels").toInt() == 4 &&
              QByteArray::fromBase64(batch.at(0).value("pixels").toString().toLatin1()).size() == 32 &&
              QByteArray::fromBase64(batch.at(1).value("pixels").toString().toLatin1()).size() == 4,
          "the pixel writes carry their rectangle, channels and bytes, in order");
    check(scene.materialTextures.value("m:1").value("tex") == uid,
          "the material pass points at the made texture");
}

// The mesh network's expression weights reach a script by name, and the blink event
// is one this host fires.
static void expressionWeights()
{
    const QJsonObject user = object("o:expr", "ExprUser",
        {scriptComponent("c:expr", "s:expr", {},
                         {input("head", "Component.Head", "c:head"), input("picture", "Component.Image", "c:image")}),
         item({val("uid", "c:head"), val("type", "Component.Head"), val("isenabled", true)})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({user}), sources, 0, error) && host.result().runs.size() == 1 &&
              host.result().runs[0].error.isEmpty(),
          "a script reads expression weights and binds a blink event");
    check(host.result().runs[0].waiting.isEmpty(), "a blink event is one the host fires");
    const auto *atStart = find(host.result(), "atStart");
    check(atStart && atStart->value == QJsonArray{0, 0}, "before the network runs, a weight is zero");
    check(host.setFaceExpressions({{{"EyeBlinkLeft", 0.8}, {"EyeBlinkRight", 0.2}}}, error) &&
              host.update(1.0, 1.0 / 30, error),
          "the weights are given to the host");
    const auto *atUpdate = find(host.result(), "atUpdate");
    check(atUpdate && atUpdate->value == QJsonArray{0.8, 0.2}, "the script reads them by name");
}

// A texture provider takes the callback the host app would call when a file is picked.
static void filePickedCallback()
{
    const QJsonObject user = object("o:pick", "PickUser",
        QJsonArray{scriptComponent("c:pick", "s:filepick", {}, QJsonArray{input("picture", "Component.Image", "c:image")})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({user}), sources, 0, error) && host.result().runs.size() == 1 &&
              host.result().runs[0].error.isEmpty(),
          "a texture provider takes a file-picked callback");
    const auto *seen = find(host.result(), "seen");
    check(seen && seen->value == QJsonArray{1, 0}, "the script goes on after setting it");
}

// A text's fill is reached through .color as well as as a colour, and the phone's
// language has a name.
static void localizedText()
{
    const QJsonObject user = object("o:text", "TextUser",
        {scriptComponent("c:text", "s:textfill", {},
                         {input("text", "Component.Text", "c:textcomp"), input("picture", "Component.Image", "c:image")}),
         item({val("uid", "c:textcomp"), val("type", "Component.Text"), val("isenabled", true), val("text", "Before"), val("size", 20)})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({user}), sources, 0, error) && host.result().runs.size() == 1 &&
              host.result().runs[0].error.isEmpty(),
          "a text's fill takes a colour and the language answers");
    const auto *seen = find(host.result(), "seen");
    check(seen && seen->value == QJsonArray{1, 1}, "the fill keeps its colour and the language is en");
    const auto *words = find(host.result(), "words");
    check(words && words->value == QJsonArray{1, 20}, "a text's words and size read as the scene stores them");
    const QJsonObject text = scriptSceneWrites(host.result()).fields.value("c:textcomp");
    const auto colorOf = [](const QJsonObject &fill) {
        for (const auto &entry : fill.value("children").toArray())
            if (entry.toObject().value("name") == "color")
                return entry.toObject().value("value").toArray();
        return QJsonArray();
    };
    QJsonObject outlineFill;
    bool outlineOn = false;
    for (const auto &entry : text.value("outlineSettings").toObject().value("children").toArray()) {
        if (entry.toObject().value("name") == "fill")
            outlineFill = entry.toObject();
        if (entry.toObject().value("name") == "enabled")
            outlineOn = entry.toObject().value("value").toBool();
    }
    check(text.value("text").toObject().value("value") == "After" && text.value("size").toObject().value("value") == 30 &&
              colorOf(text.value("textFill").toObject()) == QJsonArray{1, 1, 1, 0.5} && outlineOn && colorOf(outlineFill) == QJsonArray{1, 0, 0, 1},
          "words, size, fill and outline a script sets reach the scene's text fields");
}

// A copied subtree's own script components run, so their api is there at once.
static void copiedScripts()
{
    const QJsonObject child = object("o:copyproto", "Proto",
        {scriptComponent("c:copyproto", "s:child", {}, {})});
    const QJsonObject driver = object("o:copydriver", "Driver",
        QJsonArray{scriptComponent("c:copydriver", "s:copy", {},
                                   QJsonArray{input("child", "SceneObject", "o:copyproto"),
                                              input("picture", "Component.Image", "c:image")})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({child, driver}), sources, 0, error) && host.result().runs.size() == 3 &&
              host.result().runs[0].error.isEmpty() && host.result().runs[2].error.isEmpty(),
          "a copied object's script component runs");
    const auto *seen = find(host.result(), "seen");
    check(seen && seen->value == QJsonArray{1, 0}, "the copy's api is filled when the copy is made");
}

// An ML input placeholder carries a value a template sets before the build.
static void mlPlaceholders()
{
    const QJsonObject user = object("o:ml", "MLUser",
        QJsonArray{scriptComponent("c:ml", "s:ml", {}, QJsonArray{input("picture", "Component.Image", "c:image")})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({user}), sources, 0, error) && host.result().runs.size() == 1 && host.result().runs[0].error.isEmpty(),
          "a built ML input placeholder takes a value");
    const auto *seen = find(host.result(), "seen");
    check(seen && seen->value == QJsonArray{7, 1}, "the placeholder keeps its name and holds as many numbers as its shape");
    // The model the script built: the renderer is told of it and of the texture its picture output becomes,
    // reads the numbers the script gave, and hands back the numbers the model gave.
    bool built = false, texture = false;
    for (const auto &write : host.result().writes) {
        built = built || (write.kind == "property" && write.type == "Component.MLComponent" && write.name == "build" &&
                          write.value.toObject().value("inputs").toArray().size() == 1 && write.value.toObject().value("outputs").toArray().size() == 2);
        texture = texture || (write.kind == "property" && write.type == "Asset.Texture" && write.name == "control" &&
                              write.value.toObject().value("type") == "Provider.ModelOutputTextureProvider" &&
                              write.value.toObject().value("output") == "picture");
    }
    check(built && texture, "building a model tells the renderer of it and of its picture");
    const auto given = host.modelInputs();
    check(given.size() == 1 && given.constBegin()->value("cond") == QList<float>{2, 3, 0, 0}, "the numbers given to a model's input are handed over");
    check(host.setModelOutputs({{given.constBegin().key(), {{"numbers", {5, 6}}}}}, error) && host.update(0.1, 0.1, error),
          "a model's numbers are taken, and the next frame runs");
    const auto *later = find(host.result(), "later");
    check(later && later->value == QJsonArray{1, 6}, "loading is reported before the next frame, and the script reads the model's numbers");
}

// Older APIs: logging, device class, toEuler, light layers, trigger, destroy and setParent.
static void olderApis()
{
    const QJsonObject light = object("o:light", "Light",
                                     {item({val("uid", "c:light"), val("type", "Component.LightSource"), val("isenabled", true)})});
    const QJsonObject user = object("o:older", "Older",
        QJsonArray{scriptComponent("c:older", "s:older", {},
                                   QJsonArray{input("picture", "Component.Image", "c:image"),
                                              input("light", "Component.LightSource", "c:light"),
                                              input("camera", "Component.Camera", "c:cam"),
                                              input("child", "SceneObject", "o:child")})},
        QJsonArray{object("o:child", "Child", {})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({light, user}), sources, 0, error) && host.result().runs.size() == 1 && host.result().runs[0].error.isEmpty(),
          "the older calls run without failing the script");
    const auto *older = find(host.result(), "older"), *layers = find(host.result(), "layers");
    const auto near = [](const QJsonValue &value, double want) { return std::abs(value.toDouble(99) - want) < 1e-6; };
    check(older && near(older->value.toArray().at(0), 3) && near(older->value.toArray().at(1), 90) &&
              near(older->value.toArray().at(3), 1),
          "device class, toEuler in degrees, and a component named without its prefix");
    check(layers && near(layers->value.toArray().at(0), 0), "a light's render layer answers as a LayerSet");
    const auto edits = scriptSceneWrites(host.result());
    bool destroyed = false, reparented = false;
    for (const auto &write : host.result().writes) {
        if (write.kind == "property" && write.target == "o:child" && write.name == "enabled" && !write.value.toBool(true))
            destroyed = true;
        if (write.kind == "property" && write.target == "o:older" && write.name == "parent" && write.value.toString() == "o:cam")
            reparented = true;
    }
    check(destroyed && reparented, "destroy and setParent are recorded");
    check(edits.parents.value("o:older") == "o:cam", "the scene hangs the object where setParent put it");
    const auto *lens = find(host.result(), "lens");
    check(lens && near(lens->value.toArray().at(0), M_PI / 3) && near(lens->value.toArray().at(1), 2),
          "a camera's field of view reads in radians, and a new child is among its object's children");
    const QJsonObject camera = edits.fields.value("c:cam");
    check(near(camera.value("fov").toObject().value("value"), 90) && near(camera.value("near").toObject().value("value"), 0.5) &&
              near(camera.value("far").toObject().value("value"), 200) && near(camera.value("cameratype").toObject().value("value"), 1) &&
              near(camera.value("size").toObject().value("value"), 4),
          "a camera's lens set by a script is stored under the scene's names, the field of view in degrees");
}

// Face events reach the callbacks bound for that face.
static void faceEvents()
{
    LensScriptHost host;
    QString error;
    check(host.start(scene({object("o:f", "Faces", {scriptComponent("c:faces", "s:faces", {}, {input("picture", "Component.Image", "c:image")})})}),
                     sources, 0, error) &&
              host.result().runs.size() == 1 && host.result().runs[0].waiting.isEmpty(),
          "a script waiting for a mouth to open is not listed as waiting for something that never comes");
    check(host.faceEvent("MouthOpenedEvent", 1, error) && find(host.result(), "secondMouth") && !find(host.result(), "firstMouth"),
          "the second face's event reaches only the callback that asked for it");
    check(host.faceEvent("MouthOpenedEvent", 0, error) && find(host.result(), "firstMouth"), "an event's face is 0 unless the script says otherwise");
    check(host.faceEvent("NoSuchEvent", 0, error) && host.result().runs[0].error.isEmpty(), "an unknown event is ignored");
}

// A head a script makes for itself: it answers with the tracked faces, and the scene gets the component.
static void madeHead()
{
    const auto records = scene({object("o:m", "Maker", {scriptComponent("c:mh", "s:madehead", {}, {input("picture", "Component.Image", "c:image")})})});
    LensScriptHost host;
    QString error;
    check(host.start(records, sources, 0, error) && host.result().runs.size() == 1 && host.result().runs[0].error.isEmpty(),
          "a script may make a head for itself");
    const auto *before = find(host.result(), "before");
    check(before && before->value == QJsonArray{0, 0}, "before tracking has said anything there are no faces and a point is the corner");
    QList<QPointF> face(75, QPointF(0.5, 0.5));
    face[62] = QPointF(0.25, 0.75);
    check(host.setFaces({face}, error) && host.update(1.0 / 30, 1.0 / 30, error), "the faces are given and a frame runs");
    const auto *lip = find(host.result(), "lipSeen");
    check(lip && lip->value == QJsonArray{0.25, 0.75, 1}, "the made head gives its face's point and the number of faces");
    const LensSceneWrites writes = scriptSceneWrites(host.result());
    bool made = false;
    for (const auto &thing : writes.made)
        if (thing.type == "Component.Head" && thing.owner == "o:m") {
            made = true;
            check(writes.fields.value(thing.uid).value("attachmentPointType").toObject().value("value").toInt(-1) == 1 &&
                      writes.fields.value(thing.uid).value("faceIndex").toObject().value("value").toInt(-1) == 0,
                  "its face and attachment point reach the scene");
        }
    check(made, "the made head joins the scene on its object");
    check(host.setFaces({}, error) && host.update(2.0 / 30, 1.0 / 30, error) && find(host.result(), "lipSeen")->value == QJsonArray{0, 0, 0},
          "with the face gone the count is 0");
}

// The older "lips fix" template: a face mask's face (stored with its points) is read, and the made head's
// older calls measure the mouth against the face's height.
static void lipsFix()
{
    const auto records = scene({object("o:lf", "Lips",
                                       {item({val("uid", "c:mask"), val("type", "Component.FaceMaskVisual"), val("isenabled", true),
                                              grp("landmarks", {val("faceIndex", 1)})}),
                                        scriptComponent("c:lf", "s:lipsfix", {}, {input("picture", "Component.Image", "c:image")})})});
    LensScriptHost host;
    QString error;
    check(host.start(records, sources, 0, error) && host.result().runs.size() == 1 && host.result().runs[0].error.isEmpty(),
          "a script reads the face of a face mask");
    QList<QPointF> face(75, QPointF(0.5, 0.5));
    face[71] = QPointF(0.5, 0.25);
    face[8] = QPointF(0.5, 0.75);
    face[66] = QPointF(0.5, 0.55);
    check(host.setFaces({QList<QPointF>(75, QPointF(0.1, 0.1)), face}, error) && host.update(1.0 / 30, 1.0 / 30, error), "two faces are given and a frame runs");
    const auto *gap = find(host.result(), "gap");
    check(gap && gap->value.toArray().at(0).toInt(-1) == 1 && std::abs(gap->value.toArray().at(1).toDouble() - 0.1) < 1e-6,
          "the made head follows the mask's face, and the lip gap is measured against the face's height");
}

// Layer sets: a camera's and an object's are read from the scene (the newer 64-bit form too) and can be combined.
static void layerSets()
{
    QJsonObject camera = object("o:lc", "Layer Camera", {item({val("uid", "c:lc"), val("type", "Component.Camera"), val("isenabled", true),
                                                               QJsonObject{{"name", "layerV2"}, {"hex", "0200000000010000"}}})});
    QJsonObject holder = object("o:lh", "Holder", {scriptComponent("c:ls", "s:layers", {}, {input("picture", "Component.Image", "c:image"),
                                                                                           input("camera", "Component.Camera", "c:lc")})});
    QJsonArray fields = holder.value("children").toArray();
    fields.append(val("layer", 4));
    holder.insert("children", fields);
    LensScriptHost host;
    QString error;
    check(host.start(scene({camera, holder}), sources, 0, error) && host.result().runs.size() == 1 && host.result().runs[0].error.isEmpty(),
          "a script reads and combines layer sets");
    const auto *layers = find(host.result(), "layers");
    check(layers && layers->value == QJsonArray{2 + 1099511627776.0, 1, 12, 1}, "a camera's layers, their difference, a union and a test of membership");
    const auto *hidden = find(host.result(), "hidden");
    check(hidden && hidden->value.toDouble(-1) == 1, "an object put on no layer reads back as on none");
    bool written = false;
    for (const auto &write : host.result().writes)
        written = written || (write.target == "o:lh" && write.name == "layer" && write.value.toDouble(-1) == 0);
    check(written, "the object's new layers are recorded as a mask");
}

// Tracked heads: scripts are told where tracking put them, and objects below follow.
static void trackedHeads()
{
    const auto head = [](const char *uid, const char *component, const QJsonArray &children = {}) {
        return object(uid, "Head Binding", {item({val("uid", component), val("type", "Component.Head"), val("isenabled", true)})}, children);
    };
    QJsonObject pin = object("o:pin", "Pin", {});
    QJsonArray pinFields = pin.value("children").toArray();
    pinFields.append(val("position", QJsonArray{0, 2, 0}));
    pin.insert("children", pinFields);
    const QJsonObject reader = object("o:r", "Reader",
                                      {scriptComponent("c:lips", "s:lips", {},
                                                       {input("picture", "Component.Image", "c:image"), input("upper", "SceneObject", "o:upper"),
                                                        input("lower", "SceneObject", "o:lower"), input("pin", "SceneObject", "o:pin")})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({head("o:upper", "c:h1", {pin}), head("o:lower", "c:h2"), reader}), sources, 0, error), "the lip script starts");
    check(host.update(1.0 / 30, 1.0 / 30, error) && host.result().runs[0].error.isEmpty(), "before any face is seen a head answers from the scene");
    const auto *gap = find(host.result(), "gap");
    check(gap && gap->value.toArray().at(0) == 0, "where both heads rest in the same place");
    // Tracking puts the upper lip at (0, 10, -50), turned a quarter about z, and the lower 3 below it.
    const QQuaternion turn = QQuaternion::fromAxisAndAngle(0, 0, 1, 90);
    check(host.setTracked({{"o:upper", {QVector3D(0, 10, -50), turn}}, {"o:lower", {QVector3D(0, 7, -50), QQuaternion()}}}, error) &&
              host.update(2.0 / 30, 1.0 / 30, error),
          "tracked places are taken");
    gap = find(host.result(), "gap");
    const QJsonArray seen = gap ? gap->value.toArray() : QJsonArray{9, 9, 9, 9};
    check(std::abs(seen.at(0).toDouble() - 3) < 1e-6, "the distance between two tracked heads is what tracking says");
    check(std::abs(seen.at(1).toDouble() + 2) < 1e-6 && std::abs(seen.at(2).toDouble() - 10) < 1e-6 && std::abs(seen.at(3).toDouble() + 50) < 1e-6,
          "an object below a tracked head follows its place and turn");
    // A head not given again keeps its last place.
    check(host.setTracked({{"o:lower", {QVector3D(0, 5, -50), QQuaternion()}}}, error) && host.update(3.0 / 30, 1.0 / 30, error), "one head moves on");
    gap = find(host.result(), "gap");
    check(gap && std::abs(gap->value.toArray().at(0).toDouble() - 5) < 1e-6, "the other keeps its last place");
}

// Points of a head's fitted face model, as Head.getBarycentricPos and Head.getPosition(index) give them.
static void facePoints()
{
    const QJsonObject head = object("o:head", "Head Binding", {item({val("uid", "c:h"), val("type", "Component.Head"), val("isenabled", true)})});
    const QJsonObject reader = object("o:r", "Reader",
                                      {scriptComponent("c:pins", "s:pins", {},
                                                       {input("picture", "Component.Image", "c:image"), input("head", "Component.Head", "c:h")})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({head, reader}), sources, 0, error), "the pinning script starts");
    {
        // A script that fails gets no further calls, so the face that is never seen has a host of its own.
        LensScriptHost unseen;
        check(unseen.start(scene({head, reader}), sources, 0, error) && unseen.update(1.0 / 30, 1.0 / 30, error) &&
                  find(unseen.result(), "pinned") == nullptr && unseen.result().runs[0].error.contains("not tracked"),
              "with no face tracked the call is an error, not a place");
    }
    check(host.setTracked({{"o:head", {QVector3D(0, 0, -50), QQuaternion()}}}, error, {{"o:head", {QVector3D(2, 4, -40), QVector3D(1, 3, -60)}}}) &&
              host.update(2.0 / 30, 1.0 / 30, error),
          "a head's points are taken");
    const auto near = [](const QJsonValue &value, double want) { return std::abs(value.toDouble(99) - want) < 1e-6; };
    const auto *pinned = find(host.result(), "pinned");
    QJsonArray seen = pinned ? pinned->value.toArray() : QJsonArray{9, 9, 9, 9};
    check(near(seen.at(0), 1) && near(seen.at(1), 3) && near(seen.at(2), -60) && near(seen.at(3), 1),
          "a point's number is cut to a whole number, and getPosition of a number is that point");
    const auto *mixed = find(host.result(), "mixed");
    seen = mixed ? mixed->value.toArray() : QJsonArray{9, 9, 9, 9};
    check(near(seen.at(0), 3) && near(seen.at(1), 8) && near(seen.at(2), -140), "weights are used as given, not made to sum to one");
    check(find(host.result(), "past") == nullptr, "a number outside the model is an error");
}

// A LookAt turns its object toward its target, for scripts as for the renderer; one on a hidden object turns nothing.
static void lookAts()
{
    const auto card = [](const char *uid, const char *component, bool shown) {
        QJsonObject made = object(uid, "Card",
                                  {item({val("uid", component), val("type", "Component.LookAtComponent"), val("isenabled", true), val("aimvector", 6),
                                         val("worldup", 8), val("lookAtMode", 2), ref("target", "o:cam")})});
        QJsonArray fields = made.value("children").toArray();
        for (qsizetype i = 0; i < fields.size(); ++i)
            if (fields.at(i).toObject().value("name") == "isuserenabled")
                fields.replace(i, val("isuserenabled", shown));
        made.insert("children", fields);
        return made;
    };
    const QJsonObject head = object("o:head", "Head Binding", {item({val("uid", "c:h"), val("type", "Component.Head"), val("isenabled", true)})},
                                    {card("o:card", "c:look", true), card("o:hidden", "c:look2", false)});
    const QJsonObject reader = object("o:r", "Reader",
                                      {scriptComponent("c:looks", "s:look", {},
                                                       {input("picture", "Component.Image", "c:image"), input("card", "SceneObject", "o:card"),
                                                        input("hidden", "SceneObject", "o:hidden")})});
    LensScriptHost host;
    QString error;
    check(host.start(scene({head, reader}), sources, 0, error), "the looking script starts");
    // The head is turned a quarter about y: its z axis points along x. The camera stands as the scene has it, unturned.
    check(host.setTracked({{"o:head", {QVector3D(0, 0, -50), QQuaternion::fromAxisAndAngle(0, 1, 0, 90)}}}, error) &&
              host.update(1.0 / 30, 1.0 / 30, error) && host.result().runs[0].error.isEmpty(),
          "a script reads the turn of objects with a LookAt");
    const auto near = [](const QJsonValue &value, double want) { return std::abs(value.toDouble(99) - want) < 1e-6; };
    const auto *facing = find(host.result(), "facing");
    QJsonArray seen = facing ? facing->value.toArray() : QJsonArray{9, 9, 9, 9};
    check(near(seen.at(0), 0) && near(seen.at(1), 1), "an object that looks along the camera's direction faces as the camera does, whatever its head does");
    check(near(seen.at(2), 1) && near(seen.at(3), 0), "a LookAt on a hidden object turns nothing: the object faces as its head does");
    const auto *maths = find(host.result(), "maths");
    seen = maths ? maths->value.toArray() : QJsonArray{9, 9, 9, 9};
    check(near(seen.at(0), 1) && near(seen.at(1), 1) && near(seen.at(2), 0) && near(seen.at(3), 3), "cross products and projection on a plane");
    const auto *aim = find(host.result(), "aimVectors");
    check(aim && aim->value.toDouble() == 12, "setting the aim is recorded with the scene's number for it");
    LensScriptResult result = host.result();
    const LensSceneWrites edits = scriptSceneWrites(result);
    check(edits.fields.value("c:look").value("aimvector").toObject().value("value").toDouble() == 12, "and reaches the scene under its stored name");
    check(host.update(2.0 / 30, 1.0 / 30, error), "a second frame");
    facing = find(host.result(), "facing");
    seen = facing ? facing->value.toArray() : QJsonArray{9, 9, 9, 9};
    check(near(seen.at(0), 0) && near(seen.at(1), -1), "with the aim reversed the object faces the other way");
}

// A ScreenTransform carries a point between its own rectangle, its parent's and the screen's;
// a script moving its rectangle changes where the picture is drawn.
static void screenTransforms()
{
    const auto screenTransform = [](const char *uid, double left, double right, double bottom, double top,
                                    double offLeft = 0, double offRight = 0, double offBottom = 0, double offTop = 0) {
        return item({val("uid", uid), val("type", "Component.ScreenTransform"), val("isenabled", true),
                     grp("anchors", {val("left", left), val("right", right), val("bottom", bottom), val("top", top)}),
                     grp("offsets", {val("left", offLeft), val("right", offRight), val("bottom", offBottom), val("top", offTop)}),
                     val("scale", QJsonArray{1, 1, 1})});
    };
    const QJsonObject button = object("o:button", "Button",
                                      {screenTransform("c:button", -0.5, 0.5, -0.5, 0.5, 1, 1, -1, -1),
                                       item({val("uid", "c:touch"), val("type", "Component.TouchComponent"), val("isenabled", true)}),
                                       scriptComponent("c:st", "s:st", {}, {input("picture", "Component.Image", "c:image")})});
    const QJsonObject panel = object("o:panel", "Panel", {screenTransform("c:panel", -1, 1, -1, 1)}, {button});
    // An orthographic camera of size 20: one world unit of offset is 2/20 of the screen's
    // height and 2/(20*16/9) of its width.
    const QJsonObject ortho = object("o:ortho", "Orthographic Camera",
                                     {item({val("uid", "c:ortho"), val("type", "Component.Camera"), val("isenabled", true),
                                            val("cameratype", 1), val("size", 20)})}, {panel});
    LensScriptHost host;
    QString error;
    check(host.start(scene({ortho}), sources, 0, error), "a script with a ScreenTransform starts");
    const auto *screenSeen = find(host.result(), "screenSeen");
    const auto *localSeen = find(host.result(), "localSeen");
    const auto *worldSeen = find(host.result(), "worldSeen");
    const auto *parentSeen = find(host.result(), "parentSeen");
    const auto near = [](const QJsonValue &value, double want) { return std::abs(value.toDouble(99) - want) < 1e-6; };
    check(screenSeen && near(screenSeen->value.toArray().at(0), 0.778125) && near(screenSeen->value.toArray().at(1), 0.55),
          "a local point on the rectangle's right edge is where its offsets put it, as a screen point from the top left");
    check(localSeen && near(localSeen->value.toArray().at(0), -0.1125) && near(localSeen->value.toArray().at(1), 1.2),
          "a screen point, 0..1 from the top left, becomes a local point");
    check(worldSeen && near(worldSeen->value.toArray().at(0), 0.05625) && near(worldSeen->value.toArray().at(1), 0.4),
          "a local point becomes the world point the popup script moves to");
    check(parentSeen && near(parentSeen->value.toArray().at(0), 0) && near(parentSeen->value.toArray().at(1), 0.5),
          "a screen point in the parent's rectangle is where the button's anchors go");
    // The button has a touch component, so its script hears only the touches on its rectangle
    // (now centred at the screen point 0.75, 0.375), and a touch begun on it to its end.
    check(host.tap(0.1, 0.9, error) && !find(host.result(), "taps") && !find(host.result(), "starts"),
          "a tap beside a touchable object does not reach its script");
    check(host.tap(0.75, 0.375, error) && find(host.result(), "taps") && find(host.result(), "taps")->value.toDouble() == 1,
          "a tap on it does");
    check(host.touch(0, 0.1, 0.9, error) && host.touch(2, 0.75, 0.375, error) && find(host.result(), "ends")->value.toDouble() == 1,
          "a touch begun beside it and ended on it is not its touch");
    check(host.touch(0, 0.75, 0.375, error) && host.touch(1, 0.1, 0.9, error) && host.touch(2, 0.1, 0.9, error) &&
              find(host.result(), "starts")->value.toDouble() == 2 && find(host.result(), "ends")->value.toDouble() == 2,
          "a touch begun on it stays its touch until it ends, wherever it goes");
    LensScriptResult result = host.result();
    const LensSceneWrites edits = scriptSceneWrites(result);
    const auto anchors = edits.fields.value("c:button").value("anchors").toObject().value("children").toArray();
    if (anchors.size() != 4) {
        for (const auto &write : result.writes)
            fprintf(stderr, "write %s %s %s %s\n", qPrintable(write.kind), qPrintable(write.target), qPrintable(write.type), qPrintable(write.name));
        fprintf(stderr, "fields keys: %s\n", qPrintable(QStringList(edits.fields.keys()).join(",")));
    }
    check(anchors.size() == 4, "a moved rectangle reaches the scene");
    for (const auto &field : anchors) {
        const auto node = field.toObject();
        const QString name = node.value("name").toString();
        // Moving the rectangle's middle keeps the anchors' size: one by one. The
        // offsets are a separate part of the rectangle and are not moved.
        const double want = name == "left" ? 0 : name == "right" ? 1 : name == "bottom" ? -0.25 : 0.75;
        check(near(node.value("value"), want), "the rectangle's edges are the moved ones");
    }
}

int main()
{
    decoding();
    tracer();
    failuresAndEvents();
    prefixedEvents();
    handledEvents();
    arrayWrites();
    audioActions();
    hintActions();
    photoActions();
    frames();
    sceneWrites();
    transformWrites();
    createdThings();
    madeHead();
    lipsFix();
    layerSets();
    sharedAndLater();
    madeCameras();
    boundEvents();
    animationClips();
    oldForms();
    olderApis();
    prefabInstances();
    meshControl();
    scriptMeshes();
    proceduralTextures();
    filePickedCallback();
    expressionWeights();
    localizedText();
    copiedScripts();
    mlPlaceholders();
    libraryOrder();
    faceEvents();
    trackedHeads();
    lookAts();
    facePoints();
    screenTransforms();
    if (failures)
        return 1;
    puts("script host tests passed");
    return 0;
}
