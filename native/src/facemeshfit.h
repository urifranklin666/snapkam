#pragma once

#include <QByteArray>
#include <QList>
#include <QMatrix4x4>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QVector2D>
#include <QVector3D>

#include <array>
#include <vector>

// The original client's face mesh (CoreResources.bundle/TrackingData/Mesh_V3)
// and the small network it uses to fit that mesh to a face. The file layouts
// and the network's arithmetic were read out of the client; see
// tools/ls_object.py, tools/face_mesh_model.py and "Reading the client's
// code" in native/lens-engine.md.

// FaceMeshModel.bin. A vertex is the average plus the matrix times the weights
// (expressions first, then identity shapes), in centimetres in head space.
struct FaceMeshModel {
    int vertexCount = 0, expressions = 0, identities = 0;
    QList<QByteArray> expressionNames; // of the first `expressions` weights
    std::vector<float> average;       // 3 per vertex
    std::vector<float> matrix;        // (3 * vertexCount) rows of (expressions + identities)
    std::vector<int> repeats;         // texture vertex vertexCount + i is position vertex repeats[i]
    std::vector<quint16> corners;     // 3 per triangle, indices of texture vertices
    std::vector<QVector2D> coordinates; // per texture vertex, v counted from the bottom
    // True for our own mesh (ownmeshv3.h): its shapes are fitted with
    // fitOwnFace, not the client's network, and `average` and `matrix` are empty.
    bool own = false;
    // Triangles come in parts, in this order; partEnds[i] is the triangle after part i's last.
    enum Part { Face, LeftEyePatch, LeftEyeCorner, RightEyePatch, RightEyeCorner, MouthPatch, PartCount };
    std::array<int, PartCount> partEnds{};

    bool isEmpty() const { return vertexCount == 0; }
    // The weight's place among a fit's weights, or -1.
    int expression(const char *name) const { return int(expressionNames.indexOf(QByteArray(name))); }
    int textureVertexCount() const { return int(coordinates.size()); }
    // Position vertex of a texture vertex.
    int positionOf(int textureVertex) const
    {
        return textureVertex < vertexCount ? textureVertex : repeats[size_t(textureVertex - vertexCount)];
    }
};
bool readFaceMeshModel(const QByteArray &data, FaceMeshModel &model, QString &error);

// FaceMeshFitter.bin: four dense layers (ELU between them) and the constants
// of the arithmetic around them.
struct FaceMeshFitter {
    struct Layer {
        int inputs = 0, outputs = 0;
        std::vector<float> weights; // inputs rows of outputs
        std::vector<float> bias;
    };
    std::array<Layer, 4> layers;
    QVector3D headOffset; // added, turned by the pose, to the position
    bool isEmpty() const { return layers[0].inputs == 0; }
};
bool readFaceMeshFitter(const QByteArray &data, FaceMeshFitter &fitter, QString &error);

struct FaceMeshFit {
    bool valid = false;
    // Each position vertex in camera space: centimetres, x right, y up, the
    // camera looking along -z.
    std::vector<QVector3D> vertices;
    std::vector<float> weights; // expressions, then identity shapes
    // Head space (the model's own, centimetres) to that camera space.
    QMatrix4x4 headToCamera;
};

// EyeballsFitter.bin: where the eyeballs' middles are in head space, for an
// average face: the person's left eye (x > 0), then the right. The file also
// holds how they move with the face's shape (not read) and what the client
// uses to turn them with the gaze.
struct EyeballCentres {
    bool valid = false;
    QVector3D left, right;
    float radius = 0;
    // How the two middles move with the face's shape: six rows (left x y z,
    // right x y z, in the order and signs of the file) of `inputs` identity weights.
    int inputs = 0;
    bool firstIsLeft = true;
    float sign = 1;
    std::vector<float> matrix;
    // The middles for a fitted face: its first `inputs` identity weights move them.
    void forFace(const FaceMeshFit &fit, int expressions, QVector3D &leftOut, QVector3D &rightOut) const;
};
bool readEyeballCentres(const QByteArray &data, EyeballCentres &centres, QString &error);

// Both files from a CoreResources.bundle directory.
bool loadFaceMesh(const QString &coreResources, FaceMeshModel &model, FaceMeshFitter &fitter, QString &error);


// `landmarks`: the 68 face landmarks in pixels of a picture `frame` large,
// seen with focal length `focal` (pixels) through its middle.
FaceMeshFit fitFaceMesh(const FaceMeshModel &model, const FaceMeshFitter &fitter, const QList<QPointF> &landmarks, QSize frame,
                        double focal);
