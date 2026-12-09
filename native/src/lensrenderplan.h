#pragma once

#include <QHash>
#include <QSize>
#include <QJsonArray>
#include <QList>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <array>

// What a render target holds before the first camera of a frame draws into it.
struct LensTargetStart {
    enum class Kind {
        Keep,        // previous contents are left in place
        Camera,      // the device camera frame
        Color,       // a solid color
        Target,      // the current contents of another render target
        Unsupported, // a texture this engine cannot supply yet; `detail` names its provider
    };
    Kind kind = Kind::Keep;
    QString target;
    std::array<float, 4> color{0, 0, 0, 0};
    QString detail;
};

// One enabled visual component as a camera draws it.
struct LensVisual {
    QString component; // component UID
    QString type;      // for example "Component.PostEffectVisual"
    QString object;    // name of the owning scene object
    int renderOrder = 0;
    int sceneIndex = 0; // position in a depth-first walk of the scene
};

// One enabled camera that has a color target, with the visuals on its layers.
struct LensCameraStep {
    QString object;
    QString component; // UID of the Camera component
    qint64 renderOrder = 0;
    qint64 secondaryOrder = 0;
    quint64 layers = 0;
    QString target;
    // When set, the camera only changes its target where this texture is
    // white. `maskKind` names what can supply it: a segmentation mask name
    // ("body", "background", ...) or, for any other texture, its provider type.
    QString mask; // texture UID, empty when the camera has no mask
    QString maskKind;
    // True for the first camera of the frame that draws into `target`. Only
    // that camera applies `start`.
    bool startsTarget = false;
    LensTargetStart start;
    // A second colour attachment: a render target that what this camera draws also writes
    // (shaders' second output), cleared to `secondColor` first when `secondClears`.
    QString second;
    bool secondClears = false;
    std::array<float, 4> secondColor{0, 0, 0, 0};
    QList<LensVisual> visuals; // by render order, then scene order
};

struct LensRenderPlan {
    QString output;                // UID of the render target that is the Lens's picture (what a recording or the camera feed gets)
    // UID of the render target the Lens means for the screen of whoever wears it: the picture with
    // the Lens's own controls over it. Empty when the scene names none, or the output itself.
    QString preview;
    QStringList targets;           // every render target a step draws into or starts from
    // Render targets with a size of their own, in pixels. The others, and always the output, are the frame's size.
    QHash<QString, QSize> targetSizes;
    QList<LensCameraStep> cameras; // in drawing order
    QList<LensVisual> unseen;      // enabled visuals on no camera's layers
};

// Derives the drawing order from decoded scene records (the "records" array
// of decodeSceneRecords). Both serialized layouts are read: the older
// renderorder / renderLayer / layer / rendertarget fields and the newer
// renderOrder / layerV2 / mrtColorRenderTargets fields.
//
// Rules, inferred from 341 surveyed scenes. The original client's output for
// Lens 45603190879 confirms that a target's own input wins over the camera's;
// the rest has no reference render (see native/lens-engine.md):
//   - Cameras draw in ascending render order, then secondary order, then
//     scene order. A camera without a color target (shadow cameras) is left out.
//   - A camera draws the visuals whose object layer mask intersects its own,
//     in ascending visual render order, then scene order.
//   - A camera with a mask texture (mrtMaskTexture, or a maskTexture a script
//     assigned) draws only where the mask is set. Confirmed by the original
//     client for body masks (Lenses 60215540886 and 60138550943).
//   - The first camera to draw into a target each frame starts it from the
//     target's own setting when it has one, and otherwise from the camera's.
bool buildRenderPlan(const QJsonArray &records, LensRenderPlan &plan, QString &error);

// The rectangle a ScreenTransform covers, given its parent's rectangle and its
// anchors (left, right, bottom, top). Anchors run from -1 to 1 across the
// parent. Rectangles are in clip coordinates with y up, so QRectF::top() is
// the lower edge. Offsets, rotation and scale are not handled here.
QRectF screenTransformRect(const QRectF &parent, double left, double right, double bottom, double top);
