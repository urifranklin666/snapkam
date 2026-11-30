#pragma once

#include "gpucontext.h"
#include "segmenter.h"

#include <QImage>
#include <QList>
#include <QString>
#include <QStringList>
#include <mutex>

// SnapKam's own effects: one fragment shader drawn over the finished picture,
// on the person, the background, or everything. An effect is a text file that
// defines
//
//     vec3 effect(vec2 uv)      // uv from (0,0) top left to (1,1) bottom right
//
// and may use: pic(uv) the picture, prev(uv) the last frame as it left this
// stage (for trails), uTime seconds, uAmount 0 to 1, uSeed (a new number at
// each click on the picture), uResolution in pixels, and the helpers hash(),
// noise(), luma() and hueShift(colour, turns). Its first line may name it:
// "// name: Prism Trails".
struct EffectInfo {
    QString id;   // the file's base name
    QString name; // from its "// name:" line, else the id
    QString path;
    bool custom = false; // from the user's folder
};

class EffectStage {
public:
    enum Where { Everything = 0, Person = 1, Background = 2 };

    // The effects in these folders, by name. Later folders are the user's.
    static QList<EffectInfo> list(const QString &builtinFolder, const QString &userFolder);
    static QString nameIn(const QString &source, const QString &fallback);

    // One effect in the stack, with the part of the picture it goes on and its strength (0 to 1).
    struct Layer {
        QString source;
        int where = Everything;
        float amount = 0.7f;
    };
    static constexpr int mostLayers = 4;
    // The effects to draw, first to last: each works on the picture the one before it left.
    // An empty list turns the stage off. May be called from any thread.
    void setLayers(const QList<Layer> &layers);
    void reseed();
    // The program that makes person masks (tools/segment.py --serve); without one,
    // Person and Background draw nothing and problem() says why.
    void setSegmenter(const QString &program, const QStringList &arguments);
    void setMask(const QImage &fixed); // a given mask instead of the helper's, for still pictures
    bool active() const;
    // What stopped the effect from drawing (a shader error, no mask). Empty when all is well.
    QString problem() const;

    // `picture` with the effect on it; `camera` is what the person mask is made from.
    // Returns `picture` itself when the stage is off or cannot draw.
    QImage apply(const QImage &camera, const QImage &picture, double time);

private:
    unsigned build(const QString &source, QString &error);
    void setProblem(const QString &text);

    mutable std::mutex mutex;
    QList<Layer> wanted;
    QString trouble, segmentProgram;
    QStringList segmentArguments;
    QImage fixedMask;
    float seed = 0;
    bool maskMissing = false;

    GpuContext context;
    Segmenter segmenter;
    bool contextReady = false, contextFailed = false;
    // What one layer keeps on the GPU: its program, and two textures that take turns as its
    // output and its own last frame (what `prev` reads).
    struct Slot {
        QString built;
        unsigned program = 0;
        unsigned textures[2] = {0, 0};
        QSize size;
        int turn = 0;
        bool havePrevious = false;
    };
    Slot slots_[mostLayers];
    unsigned quad = 0, vertexArray = 0, framebuffer = 0;
    unsigned inputs[2] = {0, 0}; // the picture and the mask
};
