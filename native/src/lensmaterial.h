#pragma once

#include "facemesh.h"
#include "facewarp.h"
#include "gpupass.h"
#include "lensmesh.h"
#include "lensrenderplan.h"
#include "lensrig.h"
#include "lookat.h"

#include <QByteArray>
#include <QHash>
#include <QVector3D>
#include <QSet>
#include <QMap>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMatrix4x4>
#include <memory>

// One enabled Component.PostEffectVisual and the passes of its material.
struct LensPostEffect {
    QString component; // UID of the PostEffectVisual
    QString object;
    QString material;    // name
    QString materialUid;
    int renderOrder = 0;
    QList<GpuPass> passes;
    QString problem; // why the effect cannot be drawn; empty when its passes resolved
};

// Reads every enabled post effect from a Lens archive, ordered by the
// component's render order. Pass settings come straight from the scene
// records: defines, blend mode, color mask, properties, and textures.
// Cameras and render targets are ignored here; resolveLensDraws applies them.
// Script-driven changes are not applied. An effect whose
// settings cannot be resolved is still listed, with `problem` set.
// `time` (seconds) picks the frame of animated textures.
bool resolvePostEffects(const QByteArray &zip, QList<LensPostEffect> &effects, QString &error, double time = 0);

// One enabled FaceMaskVisual, FaceSubVisual or RetouchVisual material. They
// are drawn in screen space over the 75-point tracked face mesh.
struct LensFaceEffect {
    QString component; // UID of the visual
    QString type;
    QString object;
    QString material;    // name
    QString materialUid;
    int renderOrder = 0;
    int faceIndex = -1;
    // When 0 or more, texture coordinates are that face's position in the camera frame.
    int originalFaceIndex = -1;
    bool drawMouth = false; // selects the triangle list that covers the mouth interior
    FacePoints texCoords{};
    FacePoints maskCoords{};
    QList<GpuPass> passes;
    QString problem;
};

// One enabled Component.EyeColorVisual material: a picture drawn over the
// irises of a face.
struct LensEyeColorEffect {
    QString component;
    QString object;
    QString material;
    QString materialUid;
    int renderOrder = 0;
    int faceIndex = 0;
    int eyeIndex = 2; // 0 and 1 one eye each, 2 both
    // Fully opaque inside `inner` of the iris's radius, fading to nothing at `outer`.
    float inner = 0.75f, outer = 0.98f;
    QList<GpuPass> passes;
    QString problem;
};

// Builds the mesh for one face effect from tracked points in frame pixels.
// Returns an empty mesh when the effect's face was not found.
GpuMesh faceMesh(const LensFaceEffect &effect, const QList<FacePoints> &faces, const QList<Triangle> &triangles,
                 QSize frame);

// One enabled Component.Image material whose object sits in screen space: the
// object and its ancestors below the camera position it with ScreenTransform
// anchors only. Images placed in 3D are not listed. A Component.SpriteVisual
// placed by a SpriteAligner is listed the same way.
struct LensImageEffect {
    QString component; // UID of the Image
    QString object;
    QString material;    // name
    QString materialUid;
    int renderOrder = 0;
    QRectF rect; // clip coordinates, y up (see screenTransformRect)
    // The rectangle is turned about its middle by this much (radians, counter-clockwise), in the picture's pixels.
    double rotation = 0;
    bool flipX = false, flipY = false;
    // How a sprite's texture sits in `rect` when their shapes differ: 2 stretches
    // it, 1 covers the rectangle and overflows, 0 fits inside, 3 and 4 fit its
    // height or width and let the other side overflow.
    int textureStretch = 2;
    QSize textureSize; // of the main texture; empty when it is frame-sized
    // Set when a RectangleSetter on the object lays it over a face's crop square
    // (Provider.FaceCropTextureProvider): the face, and the square's settings. The renderer
    // then places the rectangle each frame, and leaves the image out when the face is not there.
    int cropFace = -1;
    double cropScale = 1.25, cropMouthWeight = 0.1;
    QList<GpuPass> passes;
    QString problem;
};

// Two triangles covering the Image's rectangle, with the texture's lower-left corner at (0, 0).
// One enabled Component.RenderMeshVisual material: a 3D mesh. A mesh under a
// Component.Head is placed in the head's own space (centimetres). Any other
// is drawn where the scene's stored transforms put it; when something this
// does not follow would move it (body tracking, physics, ...), `problem` says so.
struct LensMeshEffect {
    QString component; // UID of the RenderMeshVisual
    QString object;
    QString material;    // name
    QString materialUid;
    int renderOrder = 0;
    int space = 1;       // the visual's rendering space
    int headFace = -1;   // face index of the Head it hangs under; -1 for an object placed in the scene
    // How that Head is attached. 0: the head's own origin. 2: a point on the
    // face, given as weights of three Candide vertices; the head's axes are kept.
    int attachment = 0;
    std::array<int, 3> attachVertex{0, 0, 0};
    std::array<float, 3> attachWeight{0, 0, 0};
    QMatrix4x4 toHead;      // the object in the head's space
    QMatrix4x4 cameraWorld; // the camera the Head hangs under, in the world
    QMatrix4x4 world;       // an object not under a Head: where the scene puts it
    LensLookAt look;        // a LookAt on the object or above it, which turns it when drawn
    // The object's place in the scene's transform tree (LensDrawList::rig),
    // which gives its matrix each frame; -1 uses the stored matrices above.
    int node = -1;
    // The tracked face itself as the mesh (the scene's FaceRenderObjectProvider):
    // drawn with a stand-in built from the tracked points (trackedfacemesh.h).
    bool trackedFace = false;
    int trackedFaceIndex = 0;
    bool faceEyes = false, faceMouth = false;
    bool faceEyeCorners = false; // the small patches at the eyes' inner corners
    bool faceSkin = true; // the face itself; false leaves only the eye and mouth patches that are on
    // A skinned mesh: its bone weights, and the tree node each bone is.
    std::shared_ptr<LensMeshSkin> skin;
    QList<int> boneNodes;
    std::shared_ptr<GpuMesh3D> mesh;
    QList<GpuPass> passes;
    QString problem;
};

// One enabled Component.FaceStretchVisual: how far it moves each of the 115
// Candide vertices, in the model's units (x right, y up), all its features
// added up with their intensities.
struct LensStretchEffect {
    QString component; // UID of the FaceStretchVisual
    QString object;
    int renderOrder = 0;
    int faceIndex = 0;
    // 115, or empty with `problem` set: every feature at its stored intensity. In the face model's own units.
    QList<QVector3D> moves;
    // How strongly each of the 115 vertices holds the picture: 0 for a vertex the stretch does not use.
    // Stored beside each move (3 in every Lens seen); a vertex held with no move pins the picture there.
    QList<double> control;
    // The same by feature, each at intensity 1, for scripts that set a feature's weight.
    struct Feature {
        QString name;
        double intensity = 1; // as stored
        QList<QVector3D> moves;
    };
    QList<Feature> features;
    // `moves` with these weights in place of the stored intensities, by feature name.
    QList<QVector3D> weighted(const QHash<QString, double> &weights) const
    {
        if (weights.isEmpty() || moves.isEmpty())
            return moves;
        QList<QVector3D> out(moves.size());
        for (const Feature &feature : features) {
            const float weight = float(weights.value(feature.name, feature.intensity));
            for (qsizetype i = 0; i < out.size() && i < feature.moves.size(); ++i)
                out[i] += feature.moves[i] * weight;
        }
        return out;
    }
    QString problem;
};

// A FaceInsetVisual: a part of the face drawn at the visual's place in the scene (faceinset.h).
struct LensInsetEffect {
    QString component; // UID of the FaceInsetVisual
    QString object;    // name of the scene object
    QString objectUid; // for its place in the scene
    int renderOrder = 0;
    int faceIndex = 0;
    int region = 0; // as faceInsetOutline
    // A region a script defines: the face model (Candide) vertices around it, in
    // the picture. Empty for the stored regions; region 4 has no outline of its own.
    QList<int> outline;
    int subdivided = 64;
    float contraction = 0, expansion = 0, scaleFactor = 13;
    bool flipX = false, flipY = false;
};

// A scene camera, for drawing 3D objects it sees.
struct LensCamera3D {
    QMatrix4x4 world;
    bool orthographic = false;
    float fov = 60;  // degrees, vertical
    float size = 10; // height of an orthographic view
    float nearPlane = 1, farPlane = 1000;
    // 0 uses the stored field of view; other values take it from the device's camera.
    int deviceProperty = 0;
    // Set when tracking moves the camera (DeviceTracking and the like): what it
    // sees then cannot be placed from the stored scene.
    QString mover;
};

// The scene's lights, in the world.
struct LensLights {
    QList<GpuScene3D::Light> directional;
    QList<GpuScene3D::PointLight> points;
    QList<QVector3D> ambient;
    bool hasEnvironment = false;
    GpuTexture envDiffuse, envSpecular;
    float envExposure = 1, envRotation = 0;
};

// `frame` is needed to keep a texture's shape for stretch modes 0 and 1.
GpuMesh imageMesh(const LensImageEffect &effect, QSize frame = {});

// The picture the user chose for a Lens's ImagePickerTextureProvider, by the
// texture asset's UID (empty for the fallback a command line gives). A resolve
// reads it and the renderer re-resolves when the version changes.
void setImagePickerImage(const QString &texture, const QImage &image);
void clearImagePickerImages();
int imagePickerVersion();
QImage imagePickerImage(const QString &texture);

// A Lens's drawing order with the post effects and face effects each camera draws.
// One enabled Component.Head: the scene object that the tracked head places.
struct LensHeadBinding {
    QString object; // UID of the scene object
    int faceIndex = 0;
    int attachment = 0; // as LensMeshEffect::attachment
    std::array<int, 3> attachVertex{0, 0, 0};
    std::array<float, 3> attachWeight{0, 0, 0};
    QMatrix4x4 cameraWorld; // the camera it hangs under; the identity when it hangs under none
};

struct LensDrawList {
    LensRenderPlan plan;
    QList<LensHeadBinding> heads;
    // By PostEffectVisual component UID, one entry per material slot.
    QHash<QString, QList<LensPostEffect>> postEffects;
    // By visual component UID, one entry per material slot.
    QHash<QString, QList<LensFaceEffect>> faceEffects;
    QHash<QString, QList<LensEyeColorEffect>> eyeColorEffects;
    // True when a resolved pass uses an animated texture, so the list depends on `time`.
    bool animated = false;
    // True for a Lens that repaints the wearer's head bald before it draws (the hair template's
    // "ML Bald" layer, fed by a model named bald_model): the engine hides the hair its own way.
    bool hidesHair = false;
    // The Lens has a bald-head model, and its scripts or scene have every model component off.
    bool hairModelOff = false;
    // The archive member holding that model, and the settings of the face square it is fed
    // (Provider.FaceCropTextureProvider): see baldhead.h.
    QByteArray hairModelFile;
    double faceCropScale = 1.25, faceCropMouthWeight = 0.1;
    // The hair template's "ML Bald" material: where its layer fades out toward the bottom of the
    // screen (`edgecrop`, `edgeBlur`). These are the template's values, for a scene that stores none.
    double baldEdgeCrop = 0.9, baldEdgeBlur = 0.2;
    // Set when the model is run by the "Bald Character" component (a script, not the hair
    // template's layer): what the script feeds the model's second input, by its `mode`.
    bool hairModelByComponent = false;
    QList<float> hairModelCondition;
    // Models scripts built (MLComponent.build): the archive member, what each input is fed and
    // which outputs are shown as textures. The renderer runs each one every frame and hands the
    // output pictures over under their `key`, as it does a mask.
    struct Model {
        QString component;
        QString file;
        struct Input {
            QString name;
            bool crop = false; // a face's crop square of the camera picture; otherwise numbers the script gives
            int face = 0;
            double scale = 1.25, mouthWeight = 0.1;
        };
        QList<Input> inputs;
        struct Output {
            QString name, key; // `key` is empty for an output only read as numbers
        };
        QList<Output> outputs;
    };
    QList<Model> models;
    // The kinds of segmentation mask the archive's textures name ("background", "body" ...),
    // whether a camera or a material uses them.
    QStringList segmentationKinds;
    // "Face Texture" assets (Provider.FaceTextureProvider): the camera picture cut to a face. The
    // renderer makes each one every frame and hands it over under `key`, as it does a mask.
    struct FaceTexture {
        QString key;
        int faceIndex = 0, region = 0;
        double scaleX = 1, scaleY = 1, offsetX = 0, offsetY = 0;
    };
    QList<FaceTexture> faceTextures;
    // By RenderMeshVisual component UID, one entry per material slot.
    QHash<QString, QList<LensMeshEffect>> meshEffects;
    LensLights lights;
    QHash<QString, LensCamera3D> cameras; // by Camera component UID
    LensRig rig; // every scene object's transform, with its animation
    // Liquify points with a supported anchor (an eye, the nose or the mouth),
    // and how many enabled LiquifyVisual components the scene has in all.
    QList<LiquifyPoint> liquify;
    int liquifyComponents = 0;
    // By FaceStretchVisual component UID.
    QHash<QString, LensStretchEffect> stretchEffects;
    QHash<QString, LensInsetEffect> insetEffects; // by FaceInsetVisual component UID
    // Components on or below an object that follows a tracked body. No body is tracked here,
    // and the original hides such an object, with everything below it, until one is.
    QSet<QString> underBodyTracking;
    // By Image component UID, one entry per material slot. Screen-space Images only.
    QHash<QString, QList<LensImageEffect>> imageEffects;
};

// What resolveLensDraws decoded from one archive, for the next call on the
// same archive: a Lens with animated textures is resolved again every frame.
// A cached texture keeps its pixel data, so the GPU texture made from it is
// reused too. Use one cache per archive and drop it with the archive.
struct LensResolveCache {
    QJsonArray records;                     // the decoded scene
    QByteArray sceneTail;                   // the scene file after its records (animation keys)
    QHash<QByteArray, QByteArray> members;  // archive members by name (shaders)
    QHash<QByteArray, GpuTexture> textures; // decoded texture files by member name
    QHash<QByteArray, std::shared_ptr<GpuMesh3D>> meshes; // by member name
    QHash<QByteArray, std::shared_ptr<LensMeshSkin>> skins; // of skinned meshes, by member name
    // Every animated texture a resolve has met, by asset UID (ordered, so that
    // lensAnimationState lists them the same way each time).
    QMap<QString, QJsonArray> animatedProviders;
    // Video frames decoded so far, by asset UID (the frame index at the time asked for)
    // and the pictures themselves by "member:frame".
    QMap<QString, int> videoFrameByUid;
    QHash<QString, QImage> videoFrames;
};

// The frame each animated texture met so far shows at `time`. Two times with
// the same state resolve to the same draw list, other things being equal.
QList<int> lensAnimationState(const LensResolveCache &cache, double time);

// Reads the render plan (cameras, layers, render targets) and every enabled
// post effect and face effect. Other visual types appear in the plan without
// draw data.
// `time` (seconds) picks the frame of animated textures.
// `enabled` replaces the stored enabled state of components and scene objects
// by UID, and `cameraMasks` gives camera components a mask texture by UID, as
// scripts do at run time.
// What scripts changed that a resolve has to take into account besides
// enabled states and camera masks: a visual's material, by component UID,
// and the texture in a material's slot, by material UID and property name.
struct LensSceneWrites {
    QHash<QString, QString> componentMaterials;
    QHash<QString, QHash<QString, QString>> materialTextures;
    // A visual's stretch mode, by component UID.
    QHash<QString, int> componentStretch;
    // Materials scripts copied: the new UID and the material it copies, in the order made.
    QList<std::pair<QString, QString>> materialClones;
    // The gravity scripts gave to wigs, by HairVisual component UID.
    QHash<QString, QVector3D> hairGravity;
    // Scene objects and components scripts made, in the order made: a new object stands at the
    // top of the scene, a new component (a camera or a post effect) on its `owner`.
    struct Made {
        QString uid, type, owner, name;
        bool operator==(const Made &other) const { return uid == other.uid && type == other.type && owner == other.owner && name == other.name; }
    };
    QList<Made> made;
    // Subtrees scripts copied, in the order made: `source` is the scene object copied, or the
    // prefab asset whose object was instantiated; `uid` is the copy's root, which hangs under
    // `owner` (at the top of the scene when empty); `uids` gives every object and component of
    // the subtree, by its stored UID, the UID of its copy.
    struct Graft {
        QString uid, source, owner;
        QHash<QString, QString> uids;
        bool operator==(const Graft &other) const { return uid == other.uid && source == other.source && owner == other.owner && uids == other.uids; }
    };
    QList<Graft> grafts;
    // Meshes scripts built (MeshBuilder), by the mesh asset's UID: what the script host recorded
    // last, with `attributes` ({name, components}), `topology`, `vertices` (interleaved) and `indices`.
    QHash<QString, QJsonObject> scriptMeshes;
    // Pixels a script wrote into a procedural texture, by the texture's UID, in write order;
    // each is the parsed record {x, y, width, height, channels, pixels (base64)}.
    QHash<QString, QList<QJsonObject>> proceduralPixels;
    // Fields scripts set on an object or a component, as the scene stores them: by UID, then
    // by field name, the field's node without its name ({"value": ...} or {"children": [...]}).
    QHash<QString, QJsonObject> fields;
    // Objects scripts hung elsewhere, by UID: the UID of the new parent, empty for the top of the scene.
    QHash<QString, QString> parents;
    bool isEmpty() const
    {
        return componentMaterials.isEmpty() && materialTextures.isEmpty() && componentStretch.isEmpty() && materialClones.isEmpty() &&
               hairGravity.isEmpty() && made.isEmpty() && proceduralPixels.isEmpty() && fields.isEmpty() && grafts.isEmpty() && scriptMeshes.isEmpty() && parents.isEmpty();
    }
    bool operator==(const LensSceneWrites &other) const
    {
        return componentMaterials == other.componentMaterials && materialTextures == other.materialTextures &&
               componentStretch == other.componentStretch && materialClones == other.materialClones && hairGravity == other.hairGravity &&
               made == other.made && proceduralPixels == other.proceduralPixels && fields == other.fields && grafts == other.grafts && scriptMeshes == other.scriptMeshes &&
               parents == other.parents;
    }
    bool operator!=(const LensSceneWrites &other) const { return !(*this == other); }
};

bool resolveLensDraws(const QByteArray &zip, LensDrawList &draws, QString &error, double time = 0,
                      const QHash<QString, bool> &enabled = {}, const QHash<QString, QString> &cameraMasks = {},
                      LensResolveCache *cache = nullptr, const LensSceneWrites &writes = {});
