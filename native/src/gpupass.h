#pragma once

#include <QRectF>
#include "gpucontext.h"
#include "lensrenderplan.h"
#include "lensshader.h"

#include <QHash>
#include <QImage>
#include <QMatrix4x4>
#include <QVector3D>
#include <QList>
#include <QStringList>
#include <array>

struct GpuTexture {
    // Screen is the target being drawn, as it was before the pass. Target is a
    // named render target with whatever has been drawn into it so far.
    enum class Source { Image, Camera, Screen, Target };
    QString name;
    Source source = Source::Image;
    QString target;    // render target UID for Source::Target
    // A segmentation mask's kind ("background", "body", "upper_garment" ...) when the picture is
    // not in the archive but made from the camera frame: the runner takes it from `segmentationMasks`.
    QString segmentation;
    // The provider's feathering: 0 means a hard mask, otherwise its sharpness (0..1).
    float segmentationFeather = 0;
    QImage image;      // top row first; uploaded bottom row first like the engine
    // ETC2 data from a PVR container, uploaded unchanged (one entry per mip level).
    // When set it replaces `image`. Row order is whatever the file stores.
    QList<QByteArray> compressedLevels;
    bool compressedAlpha = false;
    QSize compressedSize;
    int filter = 1;    // 0 nearest, 1 linear, 2 trilinear
    int wrapU = 0;     // 0 clamp, 1 repeat, 2 mirrored repeat
    int wrapV = 0;
    bool mipmaps = false;
    // Smaller copies the file itself carries (an environment map with its blurred levels in a strip
    // below it), largest first. When set they are used as they are and none are made.
    QList<QImage> levels;
    // Part of the image that one animation frame covers, in texture
    // coordinates (x, y, width, height). Empty when the whole image is used.
    QRectF region;
};

struct GpuUniform {
    QString name;
    QList<float> values; // 1-4 components, 9 for mat3, 16 for mat4
};

// One serialized material pass, independent of the Lens it came from.
struct GpuPass {
    QString label;
    QByteArray shader;
    ShaderDefines defines;
    int blendMode = 6;
    std::array<bool, 4> colorMask{true, true, true, true};
    // Depth and culling, as the pass stores them. Only 3D draws apply them.
    bool depthTest = false, depthWrite = false, twoSided = false;
    int depthFunc = 3; // 3 is less-or-equal
    int cullMode = 1;  // 1 culls back faces
    QList<GpuUniform> uniforms;
    QList<GpuTexture> textures;
};

// Screen-space triangles. Positions are clip coordinates (x right, y up, both
// -1 to 1); the two texture coordinate sets feed the engine's texture0 and
// texture1 attributes unchanged.
struct GpuMesh {
    QList<float> positions; // x, y per vertex
    QList<float> texture0;  // u, v per vertex
    QList<float> texture1;  // u, v per vertex
    QList<float> colors;    // r, g, b, a per vertex; empty for white
    QList<quint16> indices; // three per triangle
};

// Triangles in 3D. Each vertex is 15 floats in the engine's attribute order:
// position x y z 1, normal x y z, tangent x y z w, texture0 u v, texture1 u v.
struct GpuMesh3D {
    QList<float> vertices;
    // r, g, b, a per vertex (0 to 1) when the mesh has vertex colours; empty otherwise.
    // Particle shaders take each particle's random numbers from them.
    QList<float> colors;
    QList<quint16> indices; // three per triangle
};

// Where a 3D mesh is drawn from, and the scene's lights.
struct GpuScene3D {
    QMatrix4x4 model, view, projection;
    QVector3D cameraPosition; // in the world
    float nearPlane = 1, farPlane = 1000;
    int space = 1; // the visual's rendering space (LensRenderingSpace)
    struct Light {
        QVector3D direction; // toward the light, in the world
        QVector3D color;     // already multiplied by its intensity
    };
    QList<Light> directional;
    // Lights that shine from a place, in the world; `direction` is not used.
    struct PointLight {
        QVector3D position;
        QVector3D color; // already multiplied by its intensity
    };
    QList<PointLight> points;
    // Light from everywhere, the same on every surface: colour times intensity, at most three.
    QList<QVector3D> ambient;
    // Environment maps (equirectangular), when the scene has an environment light.
    bool hasEnvironment = false;
    GpuTexture envDiffuse, envSpecular;
    float envExposure = 1, envRotation = 0;
};

// Whether opaque pictures a Lens adds to the frame get an evenly dark rim levelled to black, which
// takes away the faint box around flames and glows (the original client shows the box). Off unless set.
void setLevelGlowPictures(bool on);

// Draws material passes as full-screen post effects or screen-space meshes in a headless context.
class GpuPassRunner {
public:
    GpuPassRunner();
    ~GpuPassRunner();
    GpuPassRunner(const GpuPassRunner &) = delete;
    GpuPassRunner &operator=(const GpuPassRunner &) = delete;

    // `scenarium` is CoreResources.bundle/scenarium, the source of engine headers.
    bool init(const QString &scenarium, QString &error);
    // Applies the passes in order to the camera frame. Each pass reads the frame so far as the screen texture.
    QImage runPostEffects(const QImage &frame, const QList<GpuPass> &passes, double time, QString &error);

    // Drawing a frame with several render targets, in the order of a LensRenderPlan:
    // beginFrame, then selectTarget and drawPostEffect per camera, then endFrame.
    // Every target has the camera frame's size and starts transparent black,
    // unless the previous frame ended with `keepTargets` and had the same size:
    // then targets keep what that frame left in them.
    // `sizes` gives render targets a size of their own, by UID; the others are the frame's size.
    bool beginFrame(const QImage &frame, const QStringList &targets, QString &error, const QHash<QString, QSize> &sizes = {});
    // Later effects draw into `target`. A non-null `start` sets its contents first.
    // On failure the target is still selected and keeps its contents.
    bool selectTarget(const QString &target, const LensTargetStart *start, QString &error);
    // While `target` is set, what is drawn into the selected target also writes its shaders'
    // second output into that render target (cleared to `clear` first when given). Pass an
    // empty name before selecting another target.
    void setSecondOutput(const QString &target, const std::array<float, 4> *clear = nullptr);
    // Segmentation masks for this frame by kind, white inside, for textures that name one
    // (GpuTexture::segmentation). An effect whose mask is missing is not drawn.
    QHash<QString, QImage> segmentationMasks;
    // Draws one effect's passes, or nothing when one of them cannot be built.
    bool drawPostEffect(const QList<GpuPass> &passes, double time, QString &error);
    // Draws one visual's passes over a screen-space mesh, with the same rules.
    bool drawMesh(const QList<GpuPass> &passes, const GpuMesh &mesh, double time, QString &error);
    // Draws one visual's passes over a 3D mesh with depth testing, into the
    // current target. The target's depth buffer starts empty at beginFrame and
    // after clearDepth.
    bool drawMesh3D(const QList<GpuPass> &passes, const GpuMesh3D &mesh, const GpuScene3D &scene, double time, QString &error);
    // Redraws the current target through a grid: `vertices` holds, row by row
    // from the top, each vertex's clip position (x, y) and how far from there
    // to read the target as it was (same units). Face stretch is drawn this way.
    bool warpGrid(const QList<float> &vertices, int columns, int rows, QString &error);
    // Redraws the current target with up to eight liquify points. Each is
    // center x, y (frame pixels, y down), radius squared and exponent: inside
    // the radius the picture is read from center + d * ratio^exponent, where d
    // is the offset from the center and ratio its squared length over the
    // radius squared (the engine's liquify.glsl, in the frame's plane).
    bool liquify(const QList<std::array<float, 4>> &points, QString &error);
    // Draws a part of the camera picture over the current target. `vertices` holds, per
    // vertex: clip x, y; where in the camera picture to read (0 to 1, v from the top); and
    // how see-through it is there (0 opaque, 1 gone).
    bool drawInset(const QList<float> &vertices, const QList<quint16> &indices, QString &error);
    // Empties the current target's depth buffer, as a camera does before it draws.
    void clearDepth();
    // A masked camera: beginMask remembers the current target, and endMask
    // keeps what was drawn since only where `mask` (red channel, any size) is
    // set, blending by its value. With `invert` the mask's complement is used.
    bool beginMask(QString &error);
    bool endMask(const QImage &mask, bool invert, QString &error);
    // Reads back `output` and releases the frame. With `keepTargets` the render
    // targets stay for the next beginFrame, as they do between frames of a running Lens.
    QImage endFrame(const QString &output, QString &error, bool keepTargets = false);
    // Unbinds the GL context, for callers that draw frames from changing threads.
    void release() { context.doneCurrent(); }
    QString renderer() const { return context.renderer(); }
    bool software() const { return context.software(); }
    // Active uniforms of the last run that had no scene value or engine default.
    QStringList unsetUniforms() const { return unset; }

private:
    struct Program;
    struct Frame;
    bool twoOutputs = false; // set while a second colour attachment is in place (setSecondOutput)
    void discardFrame();
    bool draw(const QList<GpuPass> &passes, const GpuMesh *mesh, double time, QString &error, const GpuMesh3D *mesh3d = nullptr,
              const GpuScene3D *scene = nullptr);
    Frame *frame = nullptr;
    Program *program(const GpuPass &pass, QString &error, int space = 3);
    GpuContext context;
    QString headerRoot;
    QHash<QByteArray, Program *> programs;
    QStringList unset;
    unsigned quad = 0, quadBuffer = 0;
    unsigned meshArray = 0, meshBuffer = 0, meshIndices = 0;
    unsigned maskProgram = 0;
    unsigned warpProgram = 0, warpArray = 0, warpBuffer = 0, warpIndices = 0;
    unsigned liquifyProgram = 0;
    unsigned insetProgram = 0, insetArray = 0, insetBuffer = 0, insetIndexBuffer = 0;
    // Uploaded Lens textures by content and sampler settings, kept across
    // frames and dropped when unused for a while.
    struct CachedTexture {
        unsigned texture = 0;
        quint64 lastUsed = 0;
    };
    QHash<quint64, CachedTexture> textureCache;
    quint64 frameNumber = 0;
};
